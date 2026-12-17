// QingMo - 离线模板集市对话框实现
#include "ui/templatemarketdialog.h"

#include "ui/appicons.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace qingmo {

namespace {

/** 空串占位。 */
QString orDash(const QString& value, const QString& placeholder = QStringLiteral("—"))
{
    const QString trimmed = value.trimmed();
    return trimmed.isEmpty() ? placeholder : trimmed;
}

/** 模板分类归一化（空分类归入“模板”）。 */
QString normalizedTemplateCategory(const QString& category)
{
    const QString trimmed = category.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("模板") : trimmed;
}

/** 截取列表用于摘要。 */
QString joinLimited(const QStringList& values, int maxCount = 6)
{
    QStringList cleaned;
    for (const QString& value : values) {
        if (!value.trimmed().isEmpty()) {
            cleaned.append(value.trimmed());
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

/** 构造详情分组标题。 */
QLabel* makeSectionLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setProperty("section", true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

/** 构造表单字段名。 */
QLabel* makeFieldLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setProperty("fieldLabel", true);
    label->setTextFormat(Qt::PlainText);
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    return label;
}

/** 构造可复制值标签。 */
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

/** 向网格追加字段行。 */
void addGridRow(QGridLayout* grid, const QString& field, QWidget* value)
{
    const int row = grid->rowCount();
    QWidget* parent = value ? value->parentWidget() : nullptr;
    grid->addWidget(makeFieldLabel(field, parent), row, 0, Qt::AlignLeft | Qt::AlignTop);
    grid->addWidget(value, row, 1);
}

/** 构造内部确认框的滚动卡片内容。 */
QScrollArea* makeSimpleCardScroll(QWidget* parent, const QString& scrollObjectName,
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
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->addWidget(content);
    scroll->setWidget(card);
    if (outLayout) {
        *outLayout = layout;
    }
    return scroll;
}

/** 填充冲突策略下拉框。 */
void fillPolicyCombo(QComboBox* combo)
{
    combo->addItem(QStringLiteral("重命名新模板（推荐）"),
                   static_cast<int>(TemplateImportConflictPolicy::Rename));
    combo->addItem(QStringLiteral("跳过同名模板"),
                   static_cast<int>(TemplateImportConflictPolicy::Skip));
    combo->addItem(QStringLiteral("覆盖本地同名模板（需确认）"),
                   static_cast<int>(TemplateImportConflictPolicy::Overwrite));
    combo->setCurrentIndex(0);
}

/** 读取冲突策略数据。 */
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

} // namespace

// ============================ 内部确认对话框 ============================

/** 单个 .qingmo-template 导入确认框（本文件内部使用）。 */
class TemplateImportConfirmDialog : public QDialog
{
public:
    TemplateImportConfirmDialog(const QString& filePath, const TemplateSharePackage& package,
                                int conflictCount, const QStringList& conflictNames,
                                const Theme& theme, QWidget* parent)
        : QDialog(parent)
    {
        setObjectName(QStringLiteral("TemplateImportConfirmDialog"));
        setWindowTitle(QStringLiteral("导入模板包"));
        resize(540, 430);
        setMinimumSize(460, 340);
        setModal(true);

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(18, 16, 18, 16);
        root->setSpacing(10);

        auto* title = new QLabel(
            QStringLiteral("导入“%1”").arg(orDash(QFileInfo(filePath).completeBaseName(),
                                                  QStringLiteral("模板包"))),
            this);
        title->setProperty("dialogTitle", true);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        root->addWidget(title);

        auto* subtitle = new QLabel(
            QStringLiteral("请确认将导入的模板与冲突处理方式；默认重命名冲突模板，不会覆盖本地模板。"),
            this);
        subtitle->setProperty("subtitle", true);
        subtitle->setTextFormat(Qt::PlainText);
        subtitle->setWordWrap(true);
        root->addWidget(subtitle);

        QVBoxLayout* contentLayout = nullptr;
        scroll_ = makeSimpleCardScroll(this, QStringLiteral("TemplateImportScroll"), &contentLayout);
        root->addWidget(scroll_, 1);

        auto* grid = new QGridLayout();
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(8);
        grid->setColumnStretch(1, 1);
        addGridRow(grid, QStringLiteral("文件路径"),
                   makeValueLabel(filePath, scroll_, true));
        addGridRow(grid, QStringLiteral("模板数量"),
                   makeValueLabel(QStringLiteral("%1 条").arg(package.templates.size()), scroll_));
        QStringList names;
        for (const TemplateShareItem& share : package.templates) {
            names.append(share.name.trimmed());
        }
        addGridRow(grid, QStringLiteral("模板名称"),
                   makeValueLabel(orDash(joinLimited(names, 12), QStringLiteral("—")), scroll_));
        QString conflictText = conflictCount > 0
            ? QStringLiteral("%1 条%2").arg(conflictCount).arg(
                  conflictNames.isEmpty() ? QString()
                                          : QStringLiteral("：%1").arg(joinLimited(conflictNames, 8)))
            : QStringLiteral("无冲突");
        addGridRow(grid, QStringLiteral("本地同名冲突"),
                   makeValueLabel(conflictText, scroll_));
        contentLayout->addLayout(grid);

        if (!package.templates.isEmpty()) {
            const TemplateShareItem& first = package.templates.first();
            auto* previewLabel = makeSectionLabel(
                QStringLiteral("模板预览（第一条：%1）").arg(orDash(first.name.trimmed(),
                                                                  QStringLiteral("未命名"))),
                scroll_);
            contentLayout->addWidget(previewLabel);
            auto* previewEdit = new QPlainTextEdit(scroll_);
            previewEdit->setObjectName(QStringLiteral("TemplateImportPreviewText"));
            previewEdit->setReadOnly(true);
            previewEdit->setUndoRedoEnabled(false);
            previewEdit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
            previewEdit->setFocusPolicy(Qt::NoFocus);
            previewEdit->setMinimumHeight(96);
            previewEdit->setMaximumHeight(150);
            previewEdit->setPlainText(first.content.isEmpty() ? QStringLiteral("（无正文内容）")
                                                              : first.content);
            previewEdit->setAccessibleName(QStringLiteral("模板正文预览（只读纯文本）"));
            previewEdit->setAccessibleDescription(
                QStringLiteral("只读纯文本预览，不解析 HTML，不加载外部链接或图片"));
            contentLayout->addWidget(previewEdit);
        }

        if (conflictCount > 0) {
            auto* banner = makeBanner(QString(), scroll_);
            setBannerTone(banner, QStringLiteral("warning"));
            banner->setText(QStringLiteral("有 %1 条模板与本地同名冲突；选择覆盖时需再次勾选确认。")
                                .arg(conflictCount));
            contentLayout->addWidget(banner);

            auto* policyLine = new QHBoxLayout();
            policyLine->setContentsMargins(0, 4, 0, 0);
            policyLine->setSpacing(10);
            policyLine->addWidget(makeFieldLabel(QStringLiteral("冲突处理"), scroll_));
            combo_ = new ExtensionComboBox(scroll_);
            combo_->setObjectName(QStringLiteral("TemplateImportPolicy"));
            fillPolicyCombo(combo_);
            combo_->setAccessibleName(QStringLiteral("模板冲突处理策略"));
            policyLine->addWidget(combo_, 1);
            contentLayout->addLayout(policyLine);

            overwriteBox_ = new ExtensionCheckBox(
                QStringLiteral("我确认覆盖本地同名模板"), scroll_);
            overwriteBox_->setObjectName(QStringLiteral("TemplateImportOverwriteConfirm"));
            overwriteBox_->setAccessibleName(QStringLiteral("确认覆盖本地同名模板"));
            overwriteBox_->setVisible(false);
            contentLayout->addWidget(overwriteBox_);
            connect(overwriteBox_, &QCheckBox::toggled, this, [this](bool) { updateUi(); });
            connect(combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [this](int) { updateUi(); });
        } else {
            auto* banner = makeBanner(QString(), scroll_);
            setBannerTone(banner, QStringLiteral("info"));
            banner->setText(QStringLiteral("与本地模板无同名冲突，将直接导入。"));
            contentLayout->addWidget(banner);
        }
        contentLayout->addStretch(1);

        auto* buttonRow = new QHBoxLayout();
        buttonRow->setContentsMargins(0, 2, 0, 0);
        buttonRow->setSpacing(8);
        auto* cancelButton = new QPushButton(QStringLiteral("取消"), this);
        cancelButton->setObjectName(QStringLiteral("TemplateImportCancelButton"));
        cancelButton->setAutoDefault(false);
        cancelButton->setAccessibleName(QStringLiteral("取消导入模板包"));
        confirmButton_ = new QPushButton(QStringLiteral("导入"), this);
        confirmButton_->setObjectName(QStringLiteral("TemplateImportConfirmButton"));
        confirmButton_->setAutoDefault(true);
        confirmButton_->setDefault(true);
        confirmButton_->setAccessibleName(QStringLiteral("确认导入模板包"));
        buttonRow->addWidget(cancelButton);
        buttonRow->addStretch(1);
        buttonRow->addWidget(confirmButton_);
        root->addLayout(buttonRow);

        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        connect(confirmButton_, &QPushButton::clicked, this, &QDialog::accept);
        applyExtensionUiTheme(this, theme);
        if (overwriteBox_) {
            overwriteBox_->setColors(extensionUiColors(theme));
        }
        updateUi();
    }

    TemplateImportConflictPolicy policy() const
    {
        if (!combo_) {
            return TemplateImportConflictPolicy::Rename;
        }
        return policyFromCombo(combo_);
    }

    bool overwriteConfirmed() const
    {
        return overwriteBox_ && overwriteBox_->isChecked();
    }

private:
    void updateUi()
    {
        const bool overwrite = combo_ && policy() == TemplateImportConflictPolicy::Overwrite;
        if (overwriteBox_) {
            overwriteBox_->setVisible(overwrite);
            if (!overwrite) {
                QSignalBlocker blocker(overwriteBox_);
                overwriteBox_->setChecked(false);
            }
        }
        if (confirmButton_) {
            confirmButton_->setEnabled(!overwrite || overwriteConfirmed());
            confirmButton_->setToolTip(overwrite && !overwriteConfirmed()
                                           ? QStringLiteral("请先勾选确认覆盖本地同名模板")
                                           : QStringLiteral("导入模板包"));
        }
    }

    QScrollArea* scroll_ = nullptr;
    QComboBox* combo_ = nullptr;
    ExtensionCheckBox* overwriteBox_ = nullptr;
    QPushButton* confirmButton_ = nullptr;
};

/** Overwrite 二次确认框。 */
class MarketOverwriteConfirmDialog : public QDialog
{
public:
    MarketOverwriteConfirmDialog(const MarketItem& item, const MarketConflictSummary& summary,
                                 const Theme& theme, QWidget* parent)
        : QDialog(parent)
    {
        setObjectName(QStringLiteral("MarketOverwriteConfirmDialog"));
        setWindowTitle(QStringLiteral("确认覆盖本地模板"));
        resize(500, 360);
        setMinimumSize(420, 300);
        setModal(true);

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(18, 16, 18, 16);
        root->setSpacing(10);

        auto* title = new QLabel(QStringLiteral("覆盖本地同名模板？"), this);
        title->setProperty("dialogTitle", true);
        title->setTextFormat(Qt::PlainText);
        root->addWidget(title);

        auto* body = makeValueLabel(
            QStringLiteral("安装或更新“%1”时，将覆盖 %2 条本地同名模板的描述与正文，"
                           "且无法自动恢复。")
                .arg(orDash(item.title, item.id))
                .arg(qMax(1, summary.conflicts)),
            this);
        root->addWidget(body);

        auto* banner = makeBanner(QString(), this);
        setBannerTone(banner, QStringLiteral("warning"));
        const QString names = summary.conflictNames.isEmpty()
            ? QStringLiteral("（未能列出受影响模板名称）")
            : summary.conflictNames.join(QStringLiteral("\n"));
        banner->setText(QStringLiteral("受影响模板：\n%1").arg(names));
        root->addWidget(banner, 1);

        if (summary.protectedConflicts > 0) {
            auto* protectedNote = makeValueLabel(
                QStringLiteral("其中 %1 条为本地修改或非本包拥有的模板，覆盖后同样会被改写。")
                    .arg(summary.protectedConflicts),
                this, true);
            root->addWidget(protectedNote);
        }

        auto* buttonRow = new QHBoxLayout();
        buttonRow->setContentsMargins(0, 2, 0, 0);
        buttonRow->setSpacing(8);
        auto* cancelButton = new QPushButton(QStringLiteral("取消"), this);
        cancelButton->setObjectName(QStringLiteral("MarketOverwriteCancelButton"));
        cancelButton->setAutoDefault(true);
        cancelButton->setDefault(true);
        cancelButton->setAccessibleName(QStringLiteral("取消覆盖"));
        auto* confirmButton = new QPushButton(QStringLiteral("覆盖并继续"), this);
        confirmButton->setObjectName(QStringLiteral("MarketOverwriteConfirmButton"));
        confirmButton->setAutoDefault(false);
        confirmButton->setAccessibleName(QStringLiteral("确认覆盖并继续"));
        buttonRow->addStretch(1);
        buttonRow->addWidget(confirmButton);
        buttonRow->addWidget(cancelButton);
        root->addLayout(buttonRow);

        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        connect(confirmButton, &QPushButton::clicked, this, &QDialog::accept);
        applyExtensionUiTheme(this, theme);
    }
};

/** 移除确认框。 */
class MarketRemoveConfirmDialog : public QDialog
{
public:
    MarketRemoveConfirmDialog(const MarketItem& item, const MarketInstalledRecord& record,
                              const Theme& theme, QWidget* parent)
        : QDialog(parent)
    {
        setObjectName(QStringLiteral("MarketRemoveConfirmDialog"));
        setWindowTitle(QStringLiteral("移除模板包"));
        resize(500, 320);
        setMinimumSize(440, 260);
        setModal(true);

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(18, 16, 18, 16);
        root->setSpacing(10);

        auto* title = new QLabel(QStringLiteral("移除“%1”？").arg(orDash(item.title, item.id)), this);
        title->setProperty("dialogTitle", true);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        root->addWidget(title);

        const QString body = record.templates.isEmpty()
            ? QStringLiteral("将移除该模板包的安装登记（未登记模板）。模板存储中的现有模板不会自动删除。")
            : QStringLiteral("将移除安装登记，并删除未修改的模板（登记 %1 条）；"
                             "已本地修改或已被手动删除的模板会跳过并保留。")
                  .arg(record.templates.size());
        root->addWidget(makeValueLabel(body, this));

        auto* banner = makeBanner(QString(), this);
        setBannerTone(banner, QStringLiteral("info"));
        banner->setText(QStringLiteral("本地修改过的模板受到保护，不会被删除。"));
        root->addWidget(banner);
        root->addStretch(1);

        auto* buttonRow = new QHBoxLayout();
        buttonRow->setContentsMargins(0, 2, 0, 0);
        buttonRow->setSpacing(8);
        auto* cancelButton = new QPushButton(QStringLiteral("取消"), this);
        cancelButton->setObjectName(QStringLiteral("MarketRemoveCancelButton"));
        cancelButton->setAutoDefault(true);
        cancelButton->setDefault(true);
        cancelButton->setAccessibleName(QStringLiteral("取消移除"));
        auto* confirmButton = new QPushButton(QStringLiteral("移除"), this);
        confirmButton->setObjectName(QStringLiteral("MarketRemoveConfirmButton"));
        confirmButton->setAutoDefault(false);
        confirmButton->setAccessibleName(QStringLiteral("确认移除模板包"));
        buttonRow->addStretch(1);
        buttonRow->addWidget(confirmButton);
        buttonRow->addWidget(cancelButton);
        root->addLayout(buttonRow);

        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        connect(confirmButton, &QPushButton::clicked, this, &QDialog::accept);
        applyExtensionUiTheme(this, theme);
    }
};

// ============================ TemplateMarketDialog ============================

TemplateMarketDialog::TemplateMarketDialog(TemplateMarket* market, QWidget* parent)
    : QDialog(parent)
    , m_market(market)
{
    buildUi();
    m_theme = defaultExtensionUiTheme(this);
    applyTheme(m_theme);
    refreshFromMarket();

    if (m_market) {
        connect(m_market, &TemplateMarket::itemsChanged, this, [this]() {
            if (!m_busy) {
                refreshFromMarket();
            }
        });
        connect(m_market, &TemplateMarket::stateChanged, this, [this]() {
            if (!m_busy) {
                refreshFromMarket();
            }
        });
        connect(m_market, &TemplateMarket::statusMessage, this, [this](const QString& message) {
            if (!message.isEmpty()) {
                showStatus(message, QStringLiteral("info"), false);
            }
        });
    }
}

TemplateMarketDialog::~TemplateMarketDialog() = default;

TemplateMarket* TemplateMarketDialog::market() const
{
    return m_market;
}

void TemplateMarketDialog::setTheme(const Theme& theme)
{
    applyTheme(theme);
}

Theme TemplateMarketDialog::currentTheme() const
{
    return m_theme;
}

void TemplateMarketDialog::buildUi()
{
    setObjectName(QStringLiteral("TemplateMarketDialog"));
    setWindowTitle(QStringLiteral("模板集市"));
    resize(960, 600);
    setMinimumSize(720, 480);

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
    auto* titleLabel = new QLabel(QStringLiteral("模板集市"), this);
    titleLabel->setProperty("dialogTitle", true);
    titleLabel->setTextFormat(Qt::PlainText);
    titleColumn->addWidget(titleLabel);
    auto* subtitleLabel = new QLabel(
        QStringLiteral("本地优先浏览、预览并安装模板包；在线来源默认关闭且仅手动刷新，无遥测，"
                       "冲突默认重命名"),
        this);
    subtitleLabel->setProperty("subtitle", true);
    subtitleLabel->setTextFormat(Qt::PlainText);
    subtitleLabel->setWordWrap(true);
    titleColumn->addWidget(subtitleLabel);
    headerRow->addLayout(titleColumn, 1);
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("MarketSummaryLabel"));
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
    m_searchEdit->setObjectName(QStringLiteral("MarketSearch"));
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索标题、作者、标签或分类…"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setToolTip(QStringLiteral("按标题、作者、标签、分类或模板名搜索（Ctrl+F）"));
    m_searchEdit->setAccessibleName(QStringLiteral("搜索模板集市"));
    m_searchEdit->setAccessibleDescription(
        QStringLiteral("按标题、作者、标签或分类筛选模板包，快捷键 Ctrl+F"));
    m_searchIconAction = m_searchEdit->addAction(QIcon(), QLineEdit::LeadingPosition);
    m_searchEdit->setMinimumWidth(150);
    toolbar->addWidget(m_searchEdit, 1);

    m_categoryCombo = new ExtensionComboBox(this);
    m_categoryCombo->setObjectName(QStringLiteral("MarketCategoryFilter"));
    m_categoryCombo->addItem(QStringLiteral("全部"), QString());
    m_categoryCombo->setAccessibleName(QStringLiteral("按分类筛选"));
    m_categoryCombo->setAccessibleDescription(QStringLiteral("按模板分类筛选集市条目"));
    m_categoryCombo->setToolTip(QStringLiteral("按模板分类筛选"));
    m_categoryCombo->setMinimumWidth(96);
    toolbar->addWidget(m_categoryCombo);

    m_stateCombo = new ExtensionComboBox(this);
    m_stateCombo->setObjectName(QStringLiteral("MarketStateFilter"));
    m_stateCombo->addItem(QStringLiteral("全部"), 0);
    m_stateCombo->addItem(QStringLiteral("未安装"), 1);
    m_stateCombo->addItem(QStringLiteral("可更新"), 2);
    m_stateCombo->addItem(QStringLiteral("已安装"), 3);
    m_stateCombo->setAccessibleName(QStringLiteral("按安装状态筛选"));
    m_stateCombo->setAccessibleDescription(
        QStringLiteral("按全部、未安装、可更新或已安装筛选集市条目"));
    m_stateCombo->setToolTip(QStringLiteral("按安装状态筛选"));
    m_stateCombo->setMinimumWidth(92);
    toolbar->addWidget(m_stateCombo);

    m_importPackageButton = new QPushButton(QStringLiteral("导入模板包…"), this);
    m_importPackageButton->setObjectName(QStringLiteral("MarketImportPackageButton"));
    m_importPackageButton->setAutoDefault(false);
    m_importPackageButton->setToolTip(QStringLiteral("导入单个 .qingmo-template 模板分享包"));
    m_importPackageButton->setAccessibleName(QStringLiteral("导入模板包"));
    toolbar->addWidget(m_importPackageButton);

    m_sourceButton = new QToolButton(this);
    m_sourceButton->setObjectName(QStringLiteral("MarketSourceButton"));
    m_sourceButton->setText(QStringLiteral("来源"));
    m_sourceButton->setPopupMode(QToolButton::InstantPopup);
    m_sourceButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_sourceButton->setToolTip(
        QStringLiteral("选择本地文件夹、导入索引 JSON、输入在线集市地址、导入模板包或刷新（Ctrl+R）"));
    m_sourceButton->setAccessibleName(QStringLiteral("集市来源菜单"));
    m_sourceButton->setAccessibleDescription(
        QStringLiteral("打开来源菜单：本地文件夹、市场索引 JSON、在线集市地址、模板包、刷新或清除网络缓存"));
    auto* sourceMenu = new QMenu(m_sourceButton);
    sourceMenu->setObjectName(QStringLiteral("MarketSourceMenu"));
    m_chooseFolderAction = sourceMenu->addAction(QStringLiteral("选择本地文件夹…"));
    m_chooseFolderAction->setObjectName(QStringLiteral("MarketActionChooseFolder"));
    m_importIndexAction = sourceMenu->addAction(QStringLiteral("导入市场索引 JSON…"));
    m_importIndexAction->setObjectName(QStringLiteral("MarketActionImportIndex"));
    m_enterRemoteUrlAction = sourceMenu->addAction(QStringLiteral("输入在线集市地址…"));
    m_enterRemoteUrlAction->setObjectName(QStringLiteral("MarketActionEnterRemoteUrl"));
    m_enterRemoteUrlAction->setToolTip(
        QStringLiteral("输入 HTTPS 索引地址（默认关闭、仅手动刷新、不发送遥测或身份信息）"));
    m_importPackageMenuAction = sourceMenu->addAction(QStringLiteral("导入模板包…"));
    m_importPackageMenuAction->setObjectName(QStringLiteral("MarketActionImportPackage"));
    sourceMenu->addSeparator();
    m_refreshAction = sourceMenu->addAction(QStringLiteral("刷新（Ctrl+R）"));
    m_refreshAction->setObjectName(QStringLiteral("MarketActionRefresh"));
    m_clearCacheAction = sourceMenu->addAction(QStringLiteral("清除网络缓存"));
    m_clearCacheAction->setObjectName(QStringLiteral("MarketActionClearCache"));
    m_clearCacheAction->setToolTip(
        QStringLiteral("删除离线缓存的在线索引与模板包（不删除已安装模板与登记）"));
    m_sourceButton->setMenu(sourceMenu);
    toolbar->addWidget(m_sourceButton);
    root->addLayout(toolbar);

    // 来源栏
    auto* sourceBar = new QWidget(this);
    sourceBar->setObjectName(QStringLiteral("MarketSourceBar"));
    auto* sourceLayout = new QHBoxLayout(sourceBar);
    sourceLayout->setContentsMargins(2, 0, 2, 0);
    sourceLayout->setSpacing(8);
    m_sourceLabel = new ElidedLabel(QStringLiteral("尚未选择来源"), sourceBar);
    m_sourceLabel->setObjectName(QStringLiteral("MarketSourceLabel"));
    m_sourceLabel->setElideMode(Qt::ElideMiddle);
    m_sourceLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    sourceLayout->addWidget(m_sourceLabel, 1);
    m_sourceWarnings = new QLabel(sourceBar);
    m_sourceWarnings->setObjectName(QStringLiteral("MarketSourceWarnings"));
    m_sourceWarnings->setTextFormat(Qt::PlainText);
    m_sourceWarnings->setWordWrap(false);
    m_sourceWarnings->setVisible(false);
    sourceLayout->addWidget(m_sourceWarnings, 0);
    root->addWidget(sourceBar);

    // 在线来源信息 / 离线缓存横幅
    m_remoteBanner = makeBanner(QStringLiteral("MarketRemoteInfo"), this);
    setBannerTone(m_remoteBanner, QStringLiteral("info"));
    m_remoteBanner->setVisible(false);
    root->addWidget(m_remoteBanner);

    // 内联错误横幅
    m_errorBar = new QWidget(this);
    m_errorBar->setObjectName(QStringLiteral("MarketErrorBar"));
    auto* errorLayout = new QHBoxLayout(m_errorBar);
    errorLayout->setContentsMargins(0, 0, 0, 0);
    errorLayout->setSpacing(8);
    m_errorBanner = makeBanner(QStringLiteral("MarketErrorBanner"), m_errorBar);
    setBannerTone(m_errorBanner, QStringLiteral("error"));
    errorLayout->addWidget(m_errorBanner, 1);
    m_retryButton = new QPushButton(QStringLiteral("重试"), m_errorBar);
    m_retryButton->setObjectName(QStringLiteral("MarketRetryButton"));
    m_retryButton->setAutoDefault(false);
    m_retryButton->setAccessibleName(QStringLiteral("重试来源加载"));
    errorLayout->addWidget(m_retryButton, 0, Qt::AlignTop);
    m_errorBar->setVisible(false);
    root->addWidget(m_errorBar);

    // 进度条
    m_progressBar = new QProgressBar(this);
    m_progressBar->setObjectName(QStringLiteral("MarketProgressBar"));
    m_progressBar->setTextVisible(false);
    m_progressBar->setRange(0, 0);
    m_progressBar->setFixedHeight(3);
    m_progressBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_progressBar->setVisible(false);
    root->addWidget(m_progressBar);

    // 主体
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setObjectName(QStringLiteral("MarketSplitter"));
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(10);

    auto* leftWidget = new QWidget(splitter);
    leftWidget->setMinimumWidth(270);
    auto* leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);

    m_listStack = new QStackedWidget(leftWidget);
    m_listStack->setObjectName(QStringLiteral("MarketListStack"));

    m_list = new QListWidget(m_listStack);
    m_list->setObjectName(QStringLiteral("MarketPackageList"));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setAlternatingRowColors(false);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setMouseTracking(true);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setAccessibleName(QStringLiteral("模板包列表"));
    m_list->setAccessibleDescription(
        QStringLiteral("使用上下方向键选择模板包，回车执行当前主操作"));
    auto* delegate = new ExtensionCardDelegate(m_list);
    delegate->setRowHeight(84);
    m_list->setItemDelegate(delegate);
    m_list->installEventFilter(this);
    m_listStack->addWidget(m_list);

    m_onboardingPage = buildOnboardingPage();
    m_listStack->addWidget(m_onboardingPage);
    m_emptySourcePage = buildEmptySourcePage();
    m_listStack->addWidget(m_emptySourcePage);
    m_emptyFilteredPage = buildEmptyFilteredPage();
    m_listStack->addWidget(m_emptyFilteredPage);
    leftLayout->addWidget(m_listStack, 1);

    m_detailFrame = new QFrame(splitter);
    m_detailFrame->setObjectName(QStringLiteral("MarketDetail"));
    m_detailFrame->setMinimumWidth(350);
    auto* detailFrameLayout = new QVBoxLayout(m_detailFrame);
    detailFrameLayout->setContentsMargins(0, 0, 0, 0);
    detailFrameLayout->setSpacing(0);
    m_detailStack = new QStackedWidget(m_detailFrame);
    m_detailStack->setObjectName(QStringLiteral("MarketDetailStack"));

    auto* detailEmptyPage = new QWidget(m_detailStack);
    detailEmptyPage->setObjectName(QStringLiteral("MarketDetailEmptyPage"));
    auto* emptyLayout = new QVBoxLayout(detailEmptyPage);
    emptyLayout->setContentsMargins(24, 24, 24, 24);
    emptyLayout->setSpacing(8);
    emptyLayout->addStretch(1);
    auto* emptyDetailLabel = new QLabel(QStringLiteral("选择一个模板包查看详情"), detailEmptyPage);
    emptyDetailLabel->setObjectName(QStringLiteral("MarketDetailEmptyLabel"));
    emptyDetailLabel->setProperty("subtitle", true);
    emptyDetailLabel->setTextFormat(Qt::PlainText);
    emptyDetailLabel->setAlignment(Qt::AlignCenter);
    emptyDetailLabel->setWordWrap(true);
    emptyLayout->addWidget(emptyDetailLabel);
    emptyLayout->addStretch(1);
    m_detailStack->addWidget(detailEmptyPage);
    m_detailStack->addWidget(buildDetailPanel());
    detailFrameLayout->addWidget(m_detailStack);
    m_detailStack->setCurrentIndex(0);

    splitter->addWidget(leftWidget);
    splitter->addWidget(m_detailFrame);
    splitter->setStretchFactor(0, 5);
    splitter->setStretchFactor(1, 7);
    splitter->setSizes({390, 550});
    root->addWidget(splitter, 1);

    // 底部状态与关闭
    auto* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 0, 0, 0);
    bottomRow->setSpacing(8);
    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("MarketStatusLabel"));
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_statusLabel->setProperty("tone", QStringLiteral("muted"));
    m_statusLabel->setAccessibleName(QStringLiteral("操作状态"));
    bottomRow->addWidget(m_statusLabel, 1);
    m_closeButton = new QPushButton(QStringLiteral("关闭"), this);
    m_closeButton->setObjectName(QStringLiteral("MarketCloseButton"));
    m_closeButton->setAutoDefault(false);
    m_closeButton->setAccessibleName(QStringLiteral("关闭模板集市"));
    bottomRow->addWidget(m_closeButton, 0, Qt::AlignBottom);
    root->addLayout(bottomRow);

    setTabOrder(m_searchEdit, m_categoryCombo);
    setTabOrder(m_categoryCombo, m_stateCombo);
    setTabOrder(m_stateCombo, m_importPackageButton);
    setTabOrder(m_importPackageButton, m_sourceButton);
    setTabOrder(m_sourceButton, m_list);
    setTabOrder(m_list, m_templateList);
    setTabOrder(m_templateList, m_conflictCombo);
    setTabOrder(m_conflictCombo, m_primaryButton);
    setTabOrder(m_primaryButton, m_removeButton);
    setTabOrder(m_removeButton, m_closeButton);

    // 信号连接
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString&) { rebuildList(); });
    connect(m_categoryCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { rebuildList(); });
    connect(m_stateCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { rebuildList(); });
    connect(m_importPackageButton, &QPushButton::clicked, this,
            [this]() { chooseTemplatePackage(); });
    connect(m_chooseFolderAction, &QAction::triggered, this, [this]() {
        QString start = QDir::homePath();
        if (m_market) {
            if (m_market->sourceKind() == MarketSourceKind::LocalDirectory) {
                start = m_market->sourcePath();
            } else if (m_market->sourceKind() == MarketSourceKind::IndexFile) {
                start = QFileInfo(m_market->sourcePath()).absolutePath();
            }
        }
        const QString dir = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择本地模板文件夹"), start);
        if (!dir.isEmpty()) {
            QString error;
            loadLocalDirectory(dir, &error);
        }
    });
    connect(m_importIndexAction, &QAction::triggered, this, [this]() {
        QString start = QDir::homePath();
        if (m_market) {
            if (m_market->sourceKind() == MarketSourceKind::LocalDirectory) {
                start = m_market->sourcePath();
            } else if (m_market->sourceKind() == MarketSourceKind::IndexFile) {
                start = QFileInfo(m_market->sourcePath()).absolutePath();
            }
        }
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("导入市场索引 JSON"), start,
            QStringLiteral("QingMo 市场索引 (*.json);;所有文件 (*)"));
        if (!path.isEmpty()) {
            QString error;
            importIndexFile(path, &error);
        }
    });
    connect(m_enterRemoteUrlAction, &QAction::triggered, this,
            [this]() { promptRemoteUrl(); });
    connect(m_importPackageMenuAction, &QAction::triggered, this,
            [this]() { chooseTemplatePackage(); });
    connect(m_refreshAction, &QAction::triggered, this, [this]() { refresh(); });
    connect(m_clearCacheAction, &QAction::triggered, this, [this]() {
        QString error;
        if (!clearRemoteCache(&error)) {
            showStatus(QStringLiteral("清除网络缓存失败：%1")
                           .arg(orDash(error, QStringLiteral("未知错误"))),
                       QStringLiteral("error"));
        }
    });
    connect(m_list, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* current, QListWidgetItem*) {
                if (m_updatingUi || !current) {
                    return;
                }
                const QString id = current->data(Qt::UserRole).toString();
                if (!id.isEmpty()) {
                    m_selectedItemId = id;
                    updateDetail();
                }
            });
    connect(m_templateList, &QListWidget::currentRowChanged, this,
            [this](int row) { showTemplatePreviewRow(row); });
    connect(m_conflictCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                if (m_overwriteWarning && m_conflictRow) {
                    m_overwriteWarning->setVisible(
                        !m_conflictRow->isHidden()
                        && conflictPolicy() == TemplateImportConflictPolicy::Overwrite);
                    if (m_overwriteWarning->isVisible()) {
                        QTimer::singleShot(0, this, [this]() {
                            if (m_detailScroll && m_overwriteWarning
                                && m_overwriteWarning->isVisible()) {
                                m_detailScroll->ensureWidgetVisible(m_overwriteWarning, 0, 12);
                            }
                        });
                    }
                }
            });
    connect(m_primaryButton, &QPushButton::clicked, this, [this]() { onPrimaryClicked(); });
    connect(m_removeButton, &QPushButton::clicked, this, [this]() { onRemoveClicked(); });
    connect(m_closeButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_retryButton, &QPushButton::clicked, this, [this]() {
        const int action = m_lastSourceAction;
        const QString path = m_lastSourcePath;
        if (action == 1) {
            QString error;
            loadLocalDirectory(path, &error);
        } else if (action == 2) {
            QString error;
            importIndexFile(path, &error);
        } else if (action == 3) {
            QString error;
            loadRemoteIndex(QUrl(path), &error);
        } else {
            refresh();
        }
    });

    auto findPageButton = [this](const QString& name) -> QPushButton* {
        return findChild<QPushButton*>(name);
    };
    if (QPushButton* button = findPageButton(QStringLiteral("MarketEmptyChooseFolderButton"))) {
        connect(button, &QPushButton::clicked, m_chooseFolderAction, &QAction::trigger);
    }
    if (QPushButton* button = findPageButton(QStringLiteral("MarketEmptyImportIndexButton"))) {
        connect(button, &QPushButton::clicked, m_importIndexAction, &QAction::trigger);
    }
    if (QPushButton* button = findPageButton(QStringLiteral("MarketEmptyImportPackageButton"))) {
        connect(button, &QPushButton::clicked, this, [this]() { chooseTemplatePackage(); });
    }
    if (QPushButton* button = findPageButton(QStringLiteral("MarketEmptyRefreshButton"))) {
        connect(button, &QPushButton::clicked, this, [this]() { refresh(); });
    }
    if (QPushButton* button = findPageButton(QStringLiteral("MarketEmptyChangeSourceButton"))) {
        connect(button, &QPushButton::clicked, this, [this]() {
            if (m_sourceButton) {
                m_sourceButton->showMenu();
            }
        });
    }
    if (QPushButton* button = findPageButton(QStringLiteral("MarketEmptyClearButton"))) {
        connect(button, &QPushButton::clicked, this, [this]() {
            QSignalBlocker searchBlocker(m_searchEdit);
            QSignalBlocker categoryBlocker(m_categoryCombo);
            QSignalBlocker stateBlocker(m_stateCombo);
            m_searchEdit->clear();
            m_categoryCombo->setCurrentIndex(0);
            m_stateCombo->setCurrentIndex(0);
            rebuildList();
        });
    }

    auto* focusSearchShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_F), this);
    focusSearchShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(focusSearchShortcut, &QShortcut::activated, this, [this]() {
        if (m_searchEdit) {
            m_searchEdit->setFocus(Qt::ShortcutFocusReason);
            m_searchEdit->selectAll();
        }
    });
    auto* refreshShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
    refreshShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(refreshShortcut, &QShortcut::activated, this, [this]() { refresh(); });
}

QWidget* TemplateMarketDialog::buildOnboardingPage()
{
    auto* page = new QWidget(m_listStack);
    page->setObjectName(QStringLiteral("MarketEmptyOnboarding"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(22, 24, 22, 24);
    layout->setSpacing(8);
    layout->addStretch(1);
    auto* icon = new QLabel(page);
    icon->setObjectName(QStringLiteral("MarketEmptyOnboardingIcon"));
    icon->setAlignment(Qt::AlignCenter);
    icon->setFixedSize(56, 56);
    icon->setAccessibleName(QStringLiteral("模板集市图标"));
    layout->addWidget(icon, 0, Qt::AlignHCenter);
    auto* title = new QLabel(QStringLiteral("浏览离线模板集市"), page);
    title->setProperty("emptyTitle", true);
    title->setTextFormat(Qt::PlainText);
    title->setAlignment(Qt::AlignCenter);
    title->setWordWrap(true);
    layout->addWidget(title);
    auto* desc = new QLabel(
        QStringLiteral("选择本地文件夹、导入离线市场索引 JSON，或直接导入 .qingmo-template 文件。"
                       "全程离线、不收集数据；也可从来源菜单手动输入在线 HTTPS 集市地址"
                       "（默认关闭，仅手动刷新）。"),
        page);
    desc->setProperty("emptyDesc", true);
    desc->setTextFormat(Qt::PlainText);
    desc->setAlignment(Qt::AlignCenter);
    desc->setWordWrap(true);
    layout->addWidget(desc);
    auto* buttons = new QVBoxLayout();
    buttons->setContentsMargins(0, 8, 0, 0);
    buttons->setSpacing(6);
    auto* chooseButton = new QPushButton(QStringLiteral("选择本地文件夹…"), page);
    chooseButton->setObjectName(QStringLiteral("MarketEmptyChooseFolderButton"));
    chooseButton->setAutoDefault(false);
    chooseButton->setAccessibleName(QStringLiteral("选择本地模板文件夹"));
    chooseButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* secondaryRow = new QHBoxLayout();
    secondaryRow->setContentsMargins(0, 0, 0, 0);
    secondaryRow->setSpacing(6);
    auto* indexButton = new QPushButton(QStringLiteral("导入索引文件…"), page);
    indexButton->setObjectName(QStringLiteral("MarketEmptyImportIndexButton"));
    indexButton->setAutoDefault(false);
    indexButton->setAccessibleName(QStringLiteral("导入市场索引文件"));
    auto* packageButton = new QPushButton(QStringLiteral("导入模板包…"), page);
    packageButton->setObjectName(QStringLiteral("MarketEmptyImportPackageButton"));
    packageButton->setAutoDefault(false);
    packageButton->setAccessibleName(QStringLiteral("导入模板包文件"));
    secondaryRow->addWidget(indexButton, 1);
    secondaryRow->addWidget(packageButton, 1);
    buttons->addWidget(chooseButton);
    buttons->addLayout(secondaryRow);
    layout->addLayout(buttons);
    layout->addStretch(1);
    return page;
}

QWidget* TemplateMarketDialog::buildEmptySourcePage()
{
    auto* page = new QWidget(m_listStack);
    page->setObjectName(QStringLiteral("MarketEmptySource"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(22, 24, 22, 24);
    layout->setSpacing(8);
    layout->addStretch(1);
    auto* icon = new QLabel(page);
    icon->setObjectName(QStringLiteral("MarketEmptySourceIcon"));
    icon->setAlignment(Qt::AlignCenter);
    icon->setFixedSize(56, 56);
    icon->setAccessibleName(QStringLiteral("空来源图标"));
    layout->addWidget(icon, 0, Qt::AlignHCenter);
    auto* title = new QLabel(QStringLiteral("此来源中没有模板包"), page);
    title->setProperty("emptyTitle", true);
    title->setTextFormat(Qt::PlainText);
    title->setAlignment(Qt::AlignCenter);
    title->setWordWrap(true);
    layout->addWidget(title);
    m_emptySourceDesc = new QLabel(page);
    m_emptySourceDesc->setObjectName(QStringLiteral("MarketEmptySourceDesc"));
    m_emptySourceDesc->setProperty("emptyDesc", true);
    m_emptySourceDesc->setTextFormat(Qt::PlainText);
    m_emptySourceDesc->setAlignment(Qt::AlignCenter);
    m_emptySourceDesc->setWordWrap(true);
    layout->addWidget(m_emptySourceDesc);
    auto* buttons = new QHBoxLayout();
    buttons->setContentsMargins(0, 8, 0, 0);
    buttons->setSpacing(8);
    buttons->addStretch(1);
    auto* refreshButton = new QPushButton(QStringLiteral("刷新"), page);
    refreshButton->setObjectName(QStringLiteral("MarketEmptyRefreshButton"));
    refreshButton->setAutoDefault(false);
    refreshButton->setAccessibleName(QStringLiteral("刷新当前来源"));
    auto* changeButton = new QPushButton(QStringLiteral("更换来源…"), page);
    changeButton->setObjectName(QStringLiteral("MarketEmptyChangeSourceButton"));
    changeButton->setAutoDefault(false);
    changeButton->setAccessibleName(QStringLiteral("打开来源菜单更换来源"));
    buttons->addWidget(refreshButton);
    buttons->addWidget(changeButton);
    buttons->addStretch(1);
    layout->addLayout(buttons);
    layout->addStretch(1);
    return page;
}

QWidget* TemplateMarketDialog::buildEmptyFilteredPage()
{
    auto* page = new QWidget(m_listStack);
    page->setObjectName(QStringLiteral("MarketEmptyFiltered"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(22, 24, 22, 24);
    layout->setSpacing(8);
    layout->addStretch(1);
    auto* icon = new QLabel(page);
    icon->setObjectName(QStringLiteral("MarketEmptyFilteredIcon"));
    icon->setAlignment(Qt::AlignCenter);
    icon->setFixedSize(56, 56);
    icon->setAccessibleName(QStringLiteral("无匹配图标"));
    layout->addWidget(icon, 0, Qt::AlignHCenter);
    auto* title = new QLabel(QStringLiteral("没有匹配的模板包"), page);
    title->setProperty("emptyTitle", true);
    title->setTextFormat(Qt::PlainText);
    title->setAlignment(Qt::AlignCenter);
    title->setWordWrap(true);
    layout->addWidget(title);
    auto* desc = new QLabel(QStringLiteral("尝试更换关键词、分类或状态筛选。"), page);
    desc->setProperty("emptyDesc", true);
    desc->setTextFormat(Qt::PlainText);
    desc->setAlignment(Qt::AlignCenter);
    desc->setWordWrap(true);
    layout->addWidget(desc);
    auto* buttons = new QHBoxLayout();
    buttons->setContentsMargins(0, 8, 0, 0);
    buttons->setSpacing(8);
    buttons->addStretch(1);
    auto* clearButton = new QPushButton(QStringLiteral("清除搜索与筛选"), page);
    clearButton->setObjectName(QStringLiteral("MarketEmptyClearButton"));
    clearButton->setAutoDefault(false);
    clearButton->setAccessibleName(QStringLiteral("清除搜索与筛选"));
    buttons->addWidget(clearButton);
    buttons->addStretch(1);
    layout->addLayout(buttons);
    layout->addStretch(1);
    return page;
}

QWidget* TemplateMarketDialog::buildDetailPanel()
{
    auto* panel = new QWidget(m_detailStack);
    panel->setObjectName(QStringLiteral("MarketDetailPanel"));
    auto* panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(0);

    m_detailScroll = new QScrollArea(panel);
    m_detailScroll->setObjectName(QStringLiteral("MarketDetailScroll"));
    m_detailScroll->setWidgetResizable(true);
    m_detailScroll->setFrameShape(QFrame::NoFrame);
    m_detailScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_detailScroll->setFocusPolicy(Qt::NoFocus);
    m_detailScroll->viewport()->setAutoFillBackground(false);

    m_detailContent = new QWidget(m_detailScroll);
    m_detailContent->setObjectName(QStringLiteral("MarketDetailContent"));
    m_detailContent->setAutoFillBackground(false);
    auto* content = new QVBoxLayout(m_detailContent);
    content->setContentsMargins(14, 10, 14, 10);
    content->setSpacing(6);

    auto* header = new QHBoxLayout();
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(8);
    m_detailTitle = new QLabel(m_detailContent);
    m_detailTitle->setObjectName(QStringLiteral("MarketDetailTitle"));
    m_detailTitle->setTextFormat(Qt::PlainText);
    m_detailTitle->setWordWrap(true);
    m_detailTitle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    header->addWidget(m_detailTitle, 1);
    m_detailBadge = new QLabel(m_detailContent);
    m_detailBadge->setObjectName(QStringLiteral("MarketDetailStatusBadge"));
    m_detailBadge->setTextFormat(Qt::PlainText);
    m_detailBadge->setAlignment(Qt::AlignCenter);
    m_detailBadge->setProperty("badge", QStringLiteral("muted"));
    header->addWidget(m_detailBadge, 0, Qt::AlignTop);
    content->addLayout(header);

    m_detailMeta = new QLabel(m_detailContent);
    m_detailMeta->setObjectName(QStringLiteral("MarketDetailMeta"));
    m_detailMeta->setTextFormat(Qt::PlainText);
    m_detailMeta->setWordWrap(true);
    content->addWidget(m_detailMeta);

    m_detailBadgesWidget = new QWidget(m_detailContent);
    m_detailBadgesWidget->setObjectName(QStringLiteral("MarketDetailBadgesRow"));
    QSizePolicy badgesPolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    badgesPolicy.setHeightForWidth(true);
    m_detailBadgesWidget->setSizePolicy(badgesPolicy);
    m_detailBadgesLayout = new ExtensionFlowLayout(m_detailBadgesWidget, 6, 6);
    m_detailBadgesLayout->setContentsMargins(0, 0, 0, 0);
    content->addWidget(m_detailBadgesWidget);

    m_detailSummary = new QLabel(m_detailContent);
    m_detailSummary->setObjectName(QStringLiteral("MarketDetailSummary"));
    m_detailSummary->setTextFormat(Qt::PlainText);
    m_detailSummary->setWordWrap(true);
    m_detailSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    content->addWidget(m_detailSummary);

    m_licenseWarning = makeBanner(QStringLiteral("MarketDetailLicenseWarning"), m_detailContent);
    setBannerTone(m_licenseWarning, QStringLiteral("warning"));
    m_licenseWarning->setVisible(false);
    content->addWidget(m_licenseWarning);

    m_detailError = makeBanner(QStringLiteral("MarketDetailError"), m_detailContent);
    setBannerTone(m_detailError, QStringLiteral("error"));
    m_detailError->setVisible(false);
    content->addWidget(m_detailError);

    m_installedInfo = new QLabel(m_detailContent);
    m_installedInfo->setObjectName(QStringLiteral("MarketInstalledInfo"));
    m_installedInfo->setProperty("mutedPanel", true);
    m_installedInfo->setTextFormat(Qt::PlainText);
    m_installedInfo->setWordWrap(true);
    m_installedInfo->setVisible(false);
    content->addWidget(m_installedInfo);

    m_templateSectionLabel = makeSectionLabel(QStringLiteral("模板预览"), m_detailContent);
    m_templateSectionLabel->setObjectName(QStringLiteral("MarketTemplateSectionLabel"));
    content->addWidget(m_templateSectionLabel);

    m_templateList = new QListWidget(m_detailContent);
    m_templateList->setObjectName(QStringLiteral("MarketTemplateList"));
    m_templateList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_templateList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_templateList->setMinimumHeight(52);
    m_templateList->setMaximumHeight(88);
    m_templateList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_templateList->setAccessibleName(QStringLiteral("模板预览列表"));
    m_templateList->setAccessibleDescription(
        QStringLiteral("选择模板以在下方查看只读纯文本正文预览"));
    m_templateList->setFocusPolicy(Qt::StrongFocus);
    content->addWidget(m_templateList);

    m_previewText = new QPlainTextEdit(m_detailContent);
    m_previewText->setObjectName(QStringLiteral("MarketPreviewText"));
    m_previewText->setReadOnly(true);
    m_previewText->setUndoRedoEnabled(false);
    m_previewText->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_previewText->setTabChangesFocus(true);
    m_previewText->setFocusPolicy(Qt::NoFocus);
    m_previewText->setMinimumHeight(72);
    m_previewText->setMaximumHeight(128);
    m_previewText->setAccessibleName(QStringLiteral("模板正文预览（只读纯文本）"));
    m_previewText->setAccessibleDescription(
        QStringLiteral("只读纯文本预览，不解析 HTML，不加载外部链接或图片"));
    content->addWidget(m_previewText);

    m_conflictSectionLabel = makeSectionLabel(QStringLiteral("冲突预检"), m_detailContent);
    m_conflictSectionLabel->setObjectName(QStringLiteral("MarketConflictSectionLabel"));
    content->addWidget(m_conflictSectionLabel);

    m_conflictSummary = new QLabel(m_detailContent);
    m_conflictSummary->setObjectName(QStringLiteral("MarketConflictSummary"));
    m_conflictSummary->setTextFormat(Qt::PlainText);
    m_conflictSummary->setWordWrap(true);
    content->addWidget(m_conflictSummary);

    m_conflictRow = new QWidget(m_detailContent);
    m_conflictRow->setObjectName(QStringLiteral("MarketConflictRow"));
    auto* conflictLayout = new QVBoxLayout(m_conflictRow);
    conflictLayout->setContentsMargins(0, 2, 0, 0);
    conflictLayout->setSpacing(6);
    auto* policyLine = new QHBoxLayout();
    policyLine->setContentsMargins(0, 0, 0, 0);
    policyLine->setSpacing(10);
    policyLine->addWidget(makeFieldLabel(QStringLiteral("冲突处理"), m_conflictRow));
    m_conflictCombo = new ExtensionComboBox(m_conflictRow);
    m_conflictCombo->setObjectName(QStringLiteral("MarketConflictPolicy"));
    fillPolicyCombo(m_conflictCombo);
    m_conflictCombo->setAccessibleName(QStringLiteral("模板冲突处理策略"));
    m_conflictCombo->setAccessibleDescription(
        QStringLiteral("安装或更新时与本地同名模板冲突的处理方式，默认重命名新模板"));
    policyLine->addWidget(m_conflictCombo, 1);
    conflictLayout->addLayout(policyLine);
    m_overwriteWarning = new QLabel(
        QStringLiteral("覆盖将改写本地同名模板的描述与正文，执行前会再次确认。"), m_conflictRow);
    m_overwriteWarning->setObjectName(QStringLiteral("MarketOverwriteWarning"));
    m_overwriteWarning->setAccessibleName(QStringLiteral("覆盖本地模板风险提示"));
    m_overwriteWarning->setTextFormat(Qt::PlainText);
    m_overwriteWarning->setWordWrap(true);
    setBannerTone(m_overwriteWarning, QStringLiteral("warning"));
    m_overwriteWarning->setVisible(false);
    conflictLayout->addWidget(m_overwriteWarning);
    m_conflictRow->setVisible(false);
    content->addWidget(m_conflictRow);
    content->addStretch(1);

    m_detailScroll->setWidget(m_detailContent);
    panelLayout->addWidget(m_detailScroll, 1);

    auto* footer = new QFrame(panel);
    footer->setObjectName(QStringLiteral("MarketDetailFooter"));
    auto* footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(14, 10, 14, 12);
    footerLayout->setSpacing(8);
    m_removeButton = new QPushButton(QStringLiteral("移除"), footer);
    m_removeButton->setObjectName(QStringLiteral("MarketRemoveButton"));
    m_removeButton->setAutoDefault(false);
    m_removeButton->setAccessibleName(QStringLiteral("移除模板包"));
    m_removeButton->setVisible(false);
    m_primaryButton = new QPushButton(QStringLiteral("安装"), footer);
    m_primaryButton->setObjectName(QStringLiteral("MarketPrimaryButton"));
    m_primaryButton->setAutoDefault(true);
    m_primaryButton->setDefault(true);
    m_primaryButton->setAccessibleName(QStringLiteral("安装模板包"));
    footerLayout->addWidget(m_removeButton);
    footerLayout->addStretch(1);
    footerLayout->addWidget(m_primaryButton);
    panelLayout->addWidget(footer);
    return panel;
}

void TemplateMarketDialog::applyTheme(const Theme& theme)
{
    m_theme = theme;
    m_colors = applyExtensionUiTheme(this, theme);
    updateIcons();
}

void TemplateMarketDialog::updateIcons()
{
    if (m_searchIconAction) {
        m_searchIconAction->setIcon(makeAppIcon(AppIcon::Search, m_colors.mutedOnWindow));
    }
    if (m_importPackageButton) {
        m_importPackageButton->setIcon(makeAppIcon(AppIcon::Template, m_colors.text));
    }
    if (m_sourceButton) {
        m_sourceButton->setIcon(makeAppIcon(AppIcon::FolderOpen, m_colors.text));
    }
    if (m_primaryButton) {
        m_primaryButton->setIcon(makeAppIcon(AppIcon::Template, m_colors.accentText));
    }
    if (m_removeButton) {
        m_removeButton->setIcon(makeAppIcon(AppIcon::Delete, m_colors.errorOnWindow));
    }
    if (m_closeButton) {
        m_closeButton->setIcon(makeAppIcon(AppIcon::Close, m_colors.text));
    }
    if (m_retryButton) {
        m_retryButton->setIcon(makeAppIcon(AppIcon::Refresh, m_colors.accentOnSoft));
    }
    if (m_chooseFolderAction) {
        m_chooseFolderAction->setIcon(makeAppIcon(AppIcon::FolderOpen, m_colors.text));
    }
    if (m_importIndexAction) {
        m_importIndexAction->setIcon(makeAppIcon(AppIcon::Open, m_colors.text));
    }
    if (m_enterRemoteUrlAction) {
        m_enterRemoteUrlAction->setIcon(makeAppIcon(AppIcon::Open, m_colors.text));
    }
    if (m_importPackageMenuAction) {
        m_importPackageMenuAction->setIcon(makeAppIcon(AppIcon::Template, m_colors.text));
    }
    if (m_refreshAction) {
        m_refreshAction->setIcon(makeAppIcon(AppIcon::Refresh, m_colors.text));
    }
    if (m_clearCacheAction) {
        m_clearCacheAction->setIcon(makeAppIcon(AppIcon::Delete, m_colors.text));
    }
    const QList<QLabel*> icons = findChildren<QLabel*>();
    for (QLabel* label : icons) {
        if (!label) {
            continue;
        }
        if (label->objectName() == QStringLiteral("MarketEmptyOnboardingIcon")
            || label->objectName() == QStringLiteral("MarketEmptySourceIcon")
            || label->objectName() == QStringLiteral("MarketEmptyFilteredIcon")) {
            label->setPixmap(makeAppIcon(AppIcon::Market, m_colors.accent).pixmap(44, 44));
        }
    }
    if (auto* button = findChild<QPushButton*>(QStringLiteral("MarketEmptyChooseFolderButton"))) {
        button->setIcon(makeAppIcon(AppIcon::FolderOpen, m_colors.accentText));
    }
    if (auto* button = findChild<QPushButton*>(QStringLiteral("MarketEmptyImportIndexButton"))) {
        button->setIcon(makeAppIcon(AppIcon::Open, m_colors.text));
    }
    if (auto* button = findChild<QPushButton*>(QStringLiteral("MarketEmptyImportPackageButton"))) {
        button->setIcon(makeAppIcon(AppIcon::Template, m_colors.text));
    }
}

void TemplateMarketDialog::showSourceError(const QString& text, int retryAction,
                                           const QString& retryPath)
{
    m_lastSourceAction = retryAction;
    m_lastSourcePath = retryPath;
    if (m_errorBanner) {
        m_errorBanner->setText(text);
    }
    if (m_errorBar) {
        m_errorBar->setVisible(true);
    }
    if (m_retryButton) {
        m_retryButton->setVisible(true);
        m_retryButton->setAccessibleDescription(
            retryAction == 1 ? QStringLiteral("重试加载本地文件夹")
                             : (retryAction == 2
                                    ? QStringLiteral("重试导入市场索引")
                                    : (retryAction == 3 ? QStringLiteral("重试加载在线集市")
                                                        : QStringLiteral("重试刷新"))));
    }
}

void TemplateMarketDialog::clearSourceError()
{
    m_lastSourceAction = 0;
    m_lastSourcePath.clear();
    if (m_errorBanner) {
        m_errorBanner->clear();
    }
    if (m_errorBar) {
        m_errorBar->setVisible(false);
    }
}

void TemplateMarketDialog::updateSourceBar()
{
    if (!m_sourceLabel) {
        return;
    }
    if (!m_market || m_market->sourceKind() == MarketSourceKind::None) {
        m_sourceLabel->setFullText(
            QStringLiteral("尚未选择来源：请选择本地文件夹或导入市场索引 JSON"));
        m_sourceLabel->setToolTip(m_sourceLabel->fullText());
    } else {
        const bool local = m_market->sourceKind() == MarketSourceKind::LocalDirectory;
        const bool remote = m_market->sourceKind() == MarketSourceKind::RemoteIndex;
        const QString name = m_market->sourceName().trimmed().isEmpty()
            ? m_market->sourcePath()
            : m_market->sourceName();
        const QString kindLabel = local ? QStringLiteral("本地文件夹")
                                        : (remote ? QStringLiteral("在线来源")
                                                  : QStringLiteral("市场索引"));
        const QString text = QStringLiteral("%1：%2  ·  %3")
                                 .arg(kindLabel, name, m_market->sourcePath());
        m_sourceLabel->setFullText(text);
        m_sourceLabel->setToolTip(text);
        m_sourceLabel->setAccessibleName(text);
    }
    const QStringList warnings = m_market ? m_market->sourceWarnings() : QStringList();
    if (m_sourceWarnings) {
        if (warnings.isEmpty()) {
            m_sourceWarnings->setVisible(false);
            m_sourceWarnings->clear();
        } else {
            const QString warningText = QStringLiteral("提示：%1").arg(warnings.join(QStringLiteral("；")));
            m_sourceWarnings->setText(warningText);
            m_sourceWarnings->setToolTip(warningText);
            m_sourceWarnings->setAccessibleName(warningText);
            m_sourceWarnings->setVisible(true);
        }
    }
    updateRemoteBanner();
}

void TemplateMarketDialog::updateRemoteBanner()
{
    if (!m_remoteBanner) {
        return;
    }
    if (!m_market || m_market->sourceKind() != MarketSourceKind::RemoteIndex) {
        m_remoteBanner->setVisible(false);
        m_remoteBanner->clear();
        return;
    }
    const QString fetchedRaw = m_market->remoteFetchedAt();
    QString fetchedText = fetchedRaw;
    if (!fetchedRaw.trimmed().isEmpty()) {
        const QDateTime dt = QDateTime::fromString(fetchedRaw, Qt::ISODateWithMs);
        if (dt.isValid()) {
            fetchedText = dt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        }
    }
    const QString url = m_market->sourcePath();
    QString text;
    if (m_market->isRemoteOfflineCache()) {
        setBannerTone(m_remoteBanner, QStringLiteral("warning"));
        text = QStringLiteral("离线缓存：网络不可用或处于离线模式，显示上次获取的索引（%1）· 来源：%2")
                   .arg(orDash(fetchedText, QStringLiteral("未知时间")), url);
    } else {
        setBannerTone(m_remoteBanner, QStringLiteral("info"));
        text = QStringLiteral("在线来源已加载 · 仅手动刷新 · 获取时间：%1 · 不发送遥测/身份信息 · 来源：%2")
                   .arg(orDash(fetchedText, QStringLiteral("刚刚")), url);
    }
    m_remoteBanner->setText(text);
    m_remoteBanner->setToolTip(text);
    m_remoteBanner->setAccessibleName(text);
    m_remoteBanner->setVisible(true);
}

void TemplateMarketDialog::promptRemoteUrl()
{
    const QString current = (m_market && m_market->sourceKind() == MarketSourceKind::RemoteIndex)
        ? m_market->sourcePath()
        : QString();
    QString urlText;
    bool ok = false;
    if (m_remoteUrlPrompt) {
        ok = m_remoteUrlPrompt(&urlText);
    } else {
        urlText = QInputDialog::getText(
            this, QStringLiteral("输入在线集市地址"),
            QStringLiteral("在线集市索引 JSON 地址（仅 HTTPS）。\n"
                           "在线集市默认关闭，仅手动刷新；访问该地址会向对方暴露本机 IP，"
                           "不发送任何遥测、账号或安装统计信息。\n"
                           "清除网络缓存可在来源菜单操作。"),
            QLineEdit::Normal, current, &ok);
    }
    if (!ok || urlText.trimmed().isEmpty()) {
        return;
    }
    QString error;
    loadRemoteIndex(QUrl(urlText.trimmed()), &error);
}

void TemplateMarketDialog::rebuildCategoryCombo()
{
    if (!m_categoryCombo) {
        return;
    }
    const QString previous = m_categoryCombo->currentData().toString();
    QSignalBlocker blocker(m_categoryCombo);
    m_categoryCombo->clear();
    m_categoryCombo->addItem(QStringLiteral("全部"), QString());
    const QStringList categories = m_market ? m_market->categories() : QStringList();
    for (const QString& category : categories) {
        m_categoryCombo->addItem(category, category);
    }
    if (!previous.isEmpty()) {
        const int found = m_categoryCombo->findData(previous);
        m_categoryCombo->setCurrentIndex(found >= 0 ? found : 0);
    } else {
        m_categoryCombo->setCurrentIndex(0);
    }
}

void TemplateMarketDialog::updateSummary()
{
    const int total = m_market ? m_market->items().size() : 0;
    int installed = 0;
    if (m_market) {
        for (const MarketItem& item : m_market->items()) {
            if (item.installed) {
                ++installed;
            }
        }
    }
    if (m_summaryLabel) {
        m_summaryLabel->setText(QStringLiteral("共 %1 个模板包 · 已安装 %2").arg(total).arg(installed));
        m_summaryLabel->setAccessibleName(
            QStringLiteral("集市统计：共 %1 个模板包，已安装 %2 个").arg(total).arg(installed));
    }
    if (m_list) {
        m_list->setAccessibleName(QStringLiteral("模板包列表：共 %1 个条目").arg(m_list->count()));
    }
}

QVector<MarketItem> TemplateMarketDialog::filteredItems() const
{
    QVector<MarketItem> result;
    if (!m_market) {
        return result;
    }
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const QString category = m_categoryCombo ? m_categoryCombo->currentData().toString() : QString();
    const int state = m_stateCombo ? m_stateCombo->currentData().toInt() : 0;
    MarketStateFilter coreState = MarketStateFilter::All;
    if (state == 2) {
        coreState = MarketStateFilter::UpdateAvailable;
    } else if (state == 3) {
        coreState = MarketStateFilter::Installed;
    }
    const QVector<MarketItem> base = m_market->filtered(query, category, coreState);
    for (const MarketItem& item : base) {
        if (state == 1 && item.installed) {
            continue;
        }
        result.append(item);
    }
    return result;
}

void TemplateMarketDialog::badgeForItem(const MarketItem& item, QString* text, QString* tone)
{
    if (item.incompatible) {
        *text = QStringLiteral("不兼容");
        *tone = QStringLiteral("warning");
        return;
    }
    if (!item.fileExists) {
        *text = QStringLiteral("文件缺失");
        *tone = QStringLiteral("error");
        return;
    }
    if (!item.error.isEmpty() || !item.verified) {
        *text = QStringLiteral("校验失败");
        *tone = QStringLiteral("error");
        return;
    }
    if (item.updateAvailable) {
        *text = QStringLiteral("可更新");
        *tone = QStringLiteral("update");
        return;
    }
    if (item.installed) {
        *text = QStringLiteral("已安装");
        *tone = QStringLiteral("success");
        return;
    }
    *text = QStringLiteral("未安装");
    *tone = QStringLiteral("muted");
}

void TemplateMarketDialog::updateEmptyState(int visibleCount)
{
    if (!m_listStack) {
        return;
    }
    if (!m_market || m_market->sourceKind() == MarketSourceKind::None) {
        m_listStack->setCurrentIndex(1);
        return;
    }
    if (m_market->items().isEmpty()) {
        if (m_emptySourceDesc) {
            if (m_market->sourceKind() == MarketSourceKind::LocalDirectory) {
                m_emptySourceDesc->setText(
                    QStringLiteral("此文件夹中没有 .qingmo-template 文件。"));
            } else {
                m_emptySourceDesc->setText(QStringLiteral("索引中没有可显示的模板包。"));
            }
        }
        m_listStack->setCurrentIndex(2);
        return;
    }
    if (visibleCount == 0) {
        m_listStack->setCurrentIndex(3);
        return;
    }
    m_listStack->setCurrentIndex(0);
}

void TemplateMarketDialog::rebuildList()
{
    const QVector<MarketItem> items = filteredItems();
    QSignalBlocker blocker(m_list);
    m_list->clear();

    if (m_market && !m_selectedItemId.isEmpty()) {
        MarketItem probe;
        if (!m_market->item(m_selectedItemId, &probe)) {
            m_selectedItemId.clear();
        }
    } else if (!m_market) {
        m_selectedItemId.clear();
    }

    int selectedRow = -1;
    for (int i = 0; i < items.size(); ++i) {
        const MarketItem& item = items.at(i);
        QString badgeText;
        QString badgeTone;
        badgeForItem(item, &badgeText, &badgeTone);
        const QString title = orDash(item.title, item.id.left(12));
        const QString subtitle = QStringLiteral("作者：%1 · 版本：%2")
                                     .arg(orDash(item.author, QStringLiteral("未声明")),
                                          orDash(item.version));
        QString footer = QStringLiteral("分类：%1")
                             .arg(orDash(item.category, QStringLiteral("未分类")));
        if (!item.tags.isEmpty()) {
            footer += QStringLiteral(" · 标签：%1").arg(joinLimited(item.tags, 3));
        }
        auto* listItem = new QListWidgetItem(m_list);
        listItem->setData(Qt::UserRole, item.id);
        listItem->setData(ExtensionCardRole::Title, title);
        listItem->setData(ExtensionCardRole::Subtitle, subtitle);
        listItem->setData(ExtensionCardRole::Footer, footer);
        listItem->setData(ExtensionCardRole::Badge, badgeText);
        listItem->setData(ExtensionCardRole::BadgeTone, badgeTone);
        listItem->setData(ExtensionCardRole::Initial,
                          title.trimmed().isEmpty() ? QStringLiteral("?") : title.trimmed().left(1));
        listItem->setText(QStringLiteral("%1，版本 %2，%3")
                              .arg(title, orDash(item.version), badgeText));
        QString tip = QStringLiteral("%1\n作者：%2 · 版本：%3\n许可：%4 · 分类：%5")
                          .arg(title, orDash(item.author, QStringLiteral("未声明")),
                               orDash(item.version),
                               orDash(item.license, QStringLiteral("未声明")),
                               orDash(item.category, QStringLiteral("未分类")));
        if (!item.tags.isEmpty()) {
            tip += QStringLiteral("\n标签：%1").arg(item.tags.join(QStringLiteral("、")));
        }
        if (!item.summary.isEmpty()) {
            tip += QStringLiteral("\n%1").arg(item.summary);
        }
        if (!item.error.isEmpty()) {
            tip += QStringLiteral("\n%1").arg(item.error);
        }
        tip += QStringLiteral("\n状态：%1").arg(badgeText);
        listItem->setToolTip(tip);
        if (!m_selectedItemId.isEmpty() && item.id == m_selectedItemId) {
            selectedRow = i;
        }
    }

    if (selectedRow >= 0) {
        m_list->setCurrentRow(selectedRow);
        m_list->scrollToItem(m_list->item(selectedRow));
    } else if (!items.isEmpty()) {
        m_selectedItemId = items.first().id;
        m_list->setCurrentRow(0);
        m_list->scrollToItem(m_list->item(0));
    } else {
        m_list->setCurrentRow(-1);
    }
    blocker.unblock();

    updateEmptyState(items.size());
    updateSummary();
    updateDetail();
}

void TemplateMarketDialog::refreshFromMarket()
{
    updateSourceBar();
    rebuildCategoryCombo();
    rebuildList();
    updateSummary();
}

void TemplateMarketDialog::showTemplatePreviewRow(int row)
{
    if (!m_previewParsed || !m_previewText || row < 0
        || row >= m_previewPackage.templates.size()) {
        return;
    }
    const TemplateShareItem& share = m_previewPackage.templates.at(row);
    m_previewText->setPlainText(share.content.isEmpty() ? QStringLiteral("（无正文内容）")
                                                        : share.content);
    m_previewText->setAccessibleName(
        QStringLiteral("模板正文预览（只读）：%1").arg(orDash(share.name, QStringLiteral("模板"))));
}

void TemplateMarketDialog::updateTemplatePreview(const MarketItem& item, bool parsed,
                                                 const TemplateSharePackage& package,
                                                 const QString& parseError)
{
    Q_UNUSED(parseError);
    QSignalBlocker blocker(m_templateList);
    m_templateList->clear();
    QString previewText;
    if (parsed && !package.templates.isEmpty()) {
        for (int i = 0; i < package.templates.size(); ++i) {
            const TemplateShareItem& share = package.templates.at(i);
            const QString variables = share.variables.isEmpty()
                ? QString()
                : QStringLiteral(" · 变量：%1").arg(share.variables.join(QStringLiteral(", ")));
            const QString text = QStringLiteral("%1 · %2%3")
                                     .arg(orDash(share.name, QStringLiteral("未命名")),
                                          orDash(share.category, QStringLiteral("模板")), variables);
            auto* row = new QListWidgetItem(text, m_templateList);
            row->setData(Qt::UserRole, i);
            QString tip = text;
            if (!share.description.trimmed().isEmpty()) {
                tip += QStringLiteral("\n%1").arg(share.description.trimmed());
            }
            row->setToolTip(tip);
        }
        m_templateList->setCurrentRow(0);
        previewText = package.templates.first().content;
        m_templateSectionLabel->setText(
            QStringLiteral("模板预览（%1 条）").arg(package.templates.size()));
        m_templateList->setVisible(true);
    } else {
        if (item.preview.trimmed().isEmpty() && item.remote && !item.cachedLocally) {
            previewText = QStringLiteral("（远程条目：安装时下载并校验模板包后可用正文预览）");
        } else {
            previewText = item.preview.trimmed().isEmpty() ? QStringLiteral("（无预览内容）")
                                                           : item.preview;
        }
        m_templateSectionLabel->setText(
            QStringLiteral("模板预览%1")
                .arg(item.templateCount > 0 ? QStringLiteral("（%1 条）").arg(item.templateCount)
                                            : QString()));
        m_templateList->setVisible(false);
    }
    blocker.unblock();
    m_previewText->setPlainText(previewText);
    m_previewText->setAccessibleName(
        QStringLiteral("模板正文预览（只读）：%1").arg(orDash(item.title, item.id)));
}

QString TemplateMarketDialog::installedInfoText(const MarketItem& item,
                                                const MarketInstalledRecord& record)
{
    QString text = QStringLiteral("已安装版本 %1").arg(orDash(record.version));
    if (!record.installedAt.trimmed().isEmpty()) {
        const QDateTime dt = QDateTime::fromString(record.installedAt, Qt::ISODateWithMs);
        const QString when = dt.isValid() ? dt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                                          : record.installedAt;
        text += QStringLiteral(" · 登记时间 %1").arg(when);
    }
    if (item.updateAvailable) {
        if (item.contentChanged) {
            text += QStringLiteral(" · 内容已变化（同版本但包哈希不同），更新前请确认");
        } else {
            text += QStringLiteral(" · 可更新至 %1").arg(orDash(item.version, QStringLiteral("新版本")));
        }
    } else {
        text += QStringLiteral(" · 已是最新");
    }
    if (!record.fromIndex) {
        text += QStringLiteral(" · 本地裸包不支持更新");
    }
    return text;
}

void TemplateMarketDialog::updateDetailActions(const MarketItem& item, bool conflictOk,
                                               const MarketConflictSummary& summary)
{
    Q_UNUSED(conflictOk);
    Q_UNUSED(summary);
    const bool installable = item.fileExists && item.verified && item.error.isEmpty()
        && !item.incompatible;
    QString reason;
    if (item.incompatible) {
        reason = orDash(item.incompatibilityReason, QStringLiteral("与当前版本不兼容"));
    } else if (!item.fileExists) {
        reason = QStringLiteral("包文件缺失");
    } else if (!item.error.isEmpty()) {
        reason = item.error;
    } else if (!item.verified) {
        reason = QStringLiteral("模板包未通过校验");
    }
    const bool canInstall = !item.installed;
    const bool canUpdate = item.installed && item.updateAvailable;
    const bool remoteNeedsDownload = item.remote && m_market && !m_market->itemPackageCached(item.id);
    if (canInstall) {
        m_primaryButton->setText(QStringLiteral("安装"));
        m_primaryButton->setEnabled(installable && !m_busy);
        m_primaryButton->setToolTip(
            installable
                ? (remoteNeedsDownload
                       ? QStringLiteral("联网下载并安装此模板包（≤2 MiB，校验哈希）；冲突模板默认重命名")
                       : QStringLiteral("安装此模板包；冲突模板默认重命名"))
                : reason);
    } else if (canUpdate) {
        m_primaryButton->setText(QStringLiteral("更新"));
        m_primaryButton->setEnabled(installable && !m_busy);
        QString tip = reason;
        if (installable) {
            if (remoteNeedsDownload) {
                tip = item.contentChanged
                    ? QStringLiteral("同版本内容已变化，联网下载并更新前需确认")
                    : QStringLiteral("联网下载并更新到新版本 %1").arg(orDash(item.version));
            } else {
                tip = item.contentChanged
                    ? QStringLiteral("同版本内容已变化，更新前需确认")
                    : QStringLiteral("更新到新版本 %1").arg(orDash(item.version));
            }
        }
        m_primaryButton->setToolTip(tip);
    } else {
        m_primaryButton->setText(QStringLiteral("已安装"));
        m_primaryButton->setEnabled(false);
        m_primaryButton->setToolTip(QStringLiteral("已安装，当前没有可用更新"));
    }
    m_primaryButton->setAccessibleName(
        QStringLiteral("模板包主操作：%1").arg(m_primaryButton->text()));
    m_primaryButton->setAccessibleDescription(m_primaryButton->toolTip());
    m_removeButton->setVisible(item.installed);
    m_removeButton->setEnabled(item.installed && !m_busy);
    m_removeButton->setToolTip(
        QStringLiteral("移除安装登记；未修改的模板会被删除，本地修改的模板保留"));
    m_removeButton->setAccessibleDescription(m_removeButton->toolTip());
}

void TemplateMarketDialog::updateDetail()
{
    if (!m_detailStack) {
        return;
    }
    MarketItem item;
    const bool found = m_market && !m_selectedItemId.isEmpty()
        && m_market->item(m_selectedItemId, &item);
    m_previewParsed = false;
    m_previewPackage = TemplateSharePackage();
    if (!found) {
        m_detailStack->setCurrentIndex(0);
        return;
    }
    m_detailStack->setCurrentIndex(1);
    m_detailTitle->setText(orDash(item.title, item.id));
    QString badgeText;
    QString badgeTone;
    badgeForItem(item, &badgeText, &badgeTone);
    m_detailBadge->setText(badgeText);
    setBadgeTone(m_detailBadge, badgeTone);
    m_detailBadge->setAccessibleName(QStringLiteral("模板包状态：%1").arg(badgeText));

    m_detailMeta->setText(
        QStringLiteral("作者：%1 · 版本：%2 · 许可：%3")
            .arg(orDash(item.author, QStringLiteral("未声明")), orDash(item.version),
                 orDash(item.license, QStringLiteral("未声明"))));

    // 徽标行：分类 / 标签 / 索引安装量
    while (QLayoutItem* layoutItem = m_detailBadgesLayout->takeAt(0)) {
        if (QWidget* widget = layoutItem->widget()) {
            widget->hide();
            delete widget;
        }
        delete layoutItem;
    }
    auto addChip = [this](const QString& text, const QString& tooltip, bool accent) {
        auto* chip = new QLabel(text, m_detailBadgesWidget);
        chip->setTextFormat(Qt::PlainText);
        chip->setProperty("chip", accent ? QStringLiteral("accent") : QStringLiteral("true"));
        chip->setToolTip(tooltip);
        chip->setAccessibleName(text);
        chip->setAccessibleDescription(tooltip);
        repolishWidget(chip);
        m_detailBadgesLayout->addWidget(chip);
    };
    addChip(QStringLiteral("分类：%1").arg(orDash(item.category, QStringLiteral("未分类"))),
            QStringLiteral("模板分类：%1").arg(orDash(item.category, QStringLiteral("未分类"))),
            true);
    if (!item.tags.isEmpty()) {
        const int shown = qMin(4, item.tags.size());
        for (int i = 0; i < shown; ++i) {
            addChip(item.tags.at(i), QStringLiteral("标签：%1").arg(item.tags.at(i)), false);
        }
        if (item.tags.size() > shown) {
            addChip(QStringLiteral("+%1").arg(item.tags.size() - shown),
                    QStringLiteral("全部标签：%1").arg(item.tags.join(QStringLiteral("、"))), false);
        }
    }
    if (item.hasInstalls && item.installs >= 0) {
        addChip(QStringLiteral("索引提供安装量：%1").arg(item.installs),
                QStringLiteral("安装量由集市索引提供，仅作参考，未验证，也不会上报"), false);
    }
    if (item.remote) {
        addChip(item.cachedLocally ? QStringLiteral("在线条目 · 已缓存")
                                   : QStringLiteral("在线条目"),
                QStringLiteral("来自在线集市；安装时下载并校验模板包（≤2 MiB），支持离线缓存"),
                false);
    }
    m_detailBadgesWidget->updateGeometry();

    m_detailSummary->setText(orDash(item.summary, QStringLiteral("暂无摘要")));

    if (!item.licenseWarning.trimmed().isEmpty()) {
        setBannerTone(m_licenseWarning, QStringLiteral("warning"));
        m_licenseWarning->setText(QStringLiteral("许可提醒：%1").arg(item.licenseWarning));
        m_licenseWarning->setVisible(true);
    } else {
        m_licenseWarning->setVisible(false);
    }

    const bool remoteUncached = item.remote && !m_market->itemPackageCached(item.id);
    TemplateSharePackage package;
    QString parseError;
    bool parsed = false;
    if (!remoteUncached) {
        parsed = m_market->parseItemPackage(item.id, &package, &parseError);
    }
    m_previewParsed = parsed;
    if (parsed) {
        m_previewPackage = package;
    }
    updateTemplatePreview(item, parsed, package, parseError);

    QStringList errors;
    if (item.incompatible) {
        errors.append(QStringLiteral("不兼容：%1")
                          .arg(orDash(item.incompatibilityReason,
                                      QStringLiteral("与当前版本不兼容"))));
    }
    if (!item.error.trimmed().isEmpty()) {
        errors.append(item.error.trimmed());
    }
    if (!item.fileExists && item.error.trimmed().isEmpty()) {
        errors.append(QStringLiteral("包文件缺失"));
    }
    if (!parsed && !remoteUncached && !parseError.trimmed().isEmpty()
        && item.error.trimmed().isEmpty() && item.fileExists) {
        errors.append(QStringLiteral("模板包预览失败：%1").arg(parseError.trimmed()));
    }
    if (!errors.isEmpty()) {
        setBannerTone(m_detailError, QStringLiteral("error"));
        m_detailError->setText(errors.join(QStringLiteral("\n")));
        m_detailError->setVisible(true);
    } else {
        m_detailError->setVisible(false);
    }

    MarketInstalledRecord record;
    const bool hasRecord = m_market->installedRecord(item.id, &record);
    if (hasRecord) {
        m_installedInfo->setText(installedInfoText(item, record));
        m_installedInfo->setVisible(true);
    } else {
        m_installedInfo->setVisible(false);
    }

    MarketConflictSummary summary;
    QString conflictText;
    bool showConflictRow = false;
    if (remoteUncached) {
        conflictText = QStringLiteral(
            "远程条目：安装时将下载模板包（≤2 MiB）并校验大小、SHA-256 与模板格式；"
            "下载前无法预检本地冲突，冲突模板默认重命名。");
    } else {
        QString conflictError;
        summary = m_market->previewConflicts(item.id, &conflictError);
        const bool conflictOk = conflictError.isEmpty();
        if (conflictOk) {
            conflictText = QStringLiteral("共 %1 条模板 · 可新增 %2 条 · 与本地同名冲突 %3 条")
                               .arg(summary.total)
                               .arg(summary.added)
                               .arg(summary.conflicts);
            if (summary.protectedConflicts > 0) {
                conflictText += QStringLiteral("（其中 %1 条为本地修改或非本包拥有，受保护）")
                                    .arg(summary.protectedConflicts);
            }
            if (summary.conflicts > 0 && !summary.conflictNames.isEmpty()) {
                conflictText += QStringLiteral("\n冲突模板：%1")
                                    .arg(joinLimited(summary.conflictNames, 8));
            } else if (summary.conflicts == 0) {
                conflictText += QStringLiteral("\n与本地模板无同名冲突，将直接导入。");
            }
            const bool actionable = (!item.installed || item.updateAvailable) && item.fileExists
                && item.verified && item.error.isEmpty() && !item.incompatible;
            showConflictRow = summary.conflicts > 0 && actionable;
        } else {
            conflictText = QStringLiteral("冲突预检不可用：%1")
                               .arg(orDash(conflictError, QStringLiteral("无法预检")));
        }
    }
    m_conflictSummary->setText(conflictText);
    if (m_conflictCombo) {
        QSignalBlocker blocker(m_conflictCombo);
        m_conflictCombo->setCurrentIndex(0);
    }
    m_conflictRow->setVisible(showConflictRow);
    m_overwriteWarning->setVisible(false);

    updateDetailActions(item, !remoteUncached, summary);
}

TemplateImportConflictPolicy TemplateMarketDialog::conflictPolicy() const
{
    if (!m_conflictCombo || !m_conflictRow || m_conflictRow->isHidden()) {
        return TemplateImportConflictPolicy::Rename;
    }
    return policyFromCombo(m_conflictCombo);
}

void TemplateMarketDialog::setConflictPolicy(TemplateImportConflictPolicy policy)
{
    if (!m_conflictCombo) {
        return;
    }
    const int index = m_conflictCombo->findData(static_cast<int>(policy));
    if (index >= 0) {
        m_conflictCombo->setCurrentIndex(index);
    }
}

void TemplateMarketDialog::setOverwriteConfirmHandler(OverwriteConfirmHandler handler)
{
    m_overwriteConfirm = std::move(handler);
}

void TemplateMarketDialog::setRemoveConfirmHandler(RemoveConfirmHandler handler)
{
    m_removeConfirm = std::move(handler);
}

void TemplateMarketDialog::setRemoteUrlPromptHandler(RemoteUrlPromptHandler handler)
{
    m_remoteUrlPrompt = std::move(handler);
}

bool TemplateMarketDialog::requestOverwriteConfirm(const MarketItem& item,
                                                   const MarketConflictSummary& summary)
{
    if (m_overwriteConfirm) {
        return m_overwriteConfirm(item, summary);
    }
    MarketOverwriteConfirmDialog dialog(item, summary, m_theme, this);
    return dialog.exec() == QDialog::Accepted;
}

bool TemplateMarketDialog::requestRemoveConfirm(const MarketItem& item,
                                                const MarketInstalledRecord& record)
{
    if (m_removeConfirm) {
        return m_removeConfirm(item, record);
    }
    MarketRemoveConfirmDialog dialog(item, record, m_theme, this);
    return dialog.exec() == QDialog::Accepted;
}

bool TemplateMarketDialog::selectItem(const QString& itemId)
{
    MarketItem item;
    if (!m_market || !m_market->item(itemId, &item)) {
        return false;
    }
    m_selectedItemId = itemId;
    if (m_list) {
        QSignalBlocker blocker(m_list);
        for (int row = 0; row < m_list->count(); ++row) {
            if (m_list->item(row)->data(Qt::UserRole).toString() == itemId) {
                m_list->setCurrentRow(row);
                m_list->scrollToItem(m_list->item(row));
                break;
            }
        }
    }
    updateDetail();
    return true;
}

QString TemplateMarketDialog::selectedItemId() const
{
    return m_selectedItemId;
}

void TemplateMarketDialog::showStatus(const QString& text, const QString& tone, bool emitSignal)
{
    setStatusTone(m_statusLabel, text, tone);
    if (m_statusLabel) {
        m_statusLabel->setAccessibleName(QStringLiteral("操作状态：%1").arg(text));
    }
    if (emitSignal && !text.isEmpty()) {
        emit statusMessage(text);
    }
}

void TemplateMarketDialog::setBusy(bool busy)
{
    m_busy = busy;
    if (m_progressBar) {
        m_progressBar->setVisible(busy);
        m_progressBar->setRange(0, 0);
    }
    const bool enabled = !busy;
    if (m_searchEdit) {
        m_searchEdit->setEnabled(enabled);
    }
    if (m_categoryCombo) {
        m_categoryCombo->setEnabled(enabled);
    }
    if (m_stateCombo) {
        m_stateCombo->setEnabled(enabled);
    }
    if (m_importPackageButton) {
        m_importPackageButton->setEnabled(enabled);
    }
    if (m_sourceButton) {
        m_sourceButton->setEnabled(enabled);
    }
    if (m_list) {
        m_list->setEnabled(enabled);
    }
    if (m_templateList) {
        m_templateList->setEnabled(enabled);
    }
    if (m_conflictCombo) {
        m_conflictCombo->setEnabled(enabled);
    }
    if (m_retryButton) {
        m_retryButton->setEnabled(enabled);
    }
    const QList<QWidget*> pages = {m_onboardingPage, m_emptySourcePage, m_emptyFilteredPage};
    for (QWidget* page : pages) {
        if (!page) {
            continue;
        }
        const QList<QPushButton*> buttons = page->findChildren<QPushButton*>();
        for (QPushButton* button : buttons) {
            button->setEnabled(enabled);
        }
    }
    if (busy) {
        if (m_primaryButton) {
            m_primaryButton->setEnabled(false);
        }
        if (m_removeButton) {
            m_removeButton->setEnabled(false);
        }
    } else {
        updateDetail();
    }
}

bool TemplateMarketDialog::loadLocalDirectory(const QString& dirPath, QString* error)
{
    if (!m_market) {
        if (error) {
            *error = QStringLiteral("未配置模板集市");
        }
        showStatus(QStringLiteral("加载本地文件夹失败：未配置模板集市"), QStringLiteral("error"));
        return false;
    }
    if (m_busy) {
        if (error) {
            *error = QStringLiteral("正在处理其他操作，请稍候");
        }
        return false;
    }
    setBusy(true);
    QString err;
    const bool ok = m_market->loadLocalDirectory(dirPath, &err);
    setBusy(false);
    if (!ok) {
        const QString message = orDash(err, QStringLiteral("未知错误"));
        if (error) {
            *error = message;
        }
        showSourceError(QStringLiteral("加载本地文件夹失败：%1").arg(message), 1, dirPath);
        refreshFromMarket();
        showStatus(QStringLiteral("加载本地文件夹失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    clearSourceError();
    refreshFromMarket();
    QString msg = QStringLiteral("已加载本地文件夹：%1（%2 个模板包）")
                      .arg(orDash(m_market->sourceName(), QStringLiteral("本地文件夹")))
                      .arg(m_market->items().size());
    const QStringList warnings = m_market->sourceWarnings();
    if (!warnings.isEmpty()) {
        msg += QStringLiteral("；") + warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, warnings.isEmpty() ? QStringLiteral("success") : QStringLiteral("info"));
    return true;
}

bool TemplateMarketDialog::importIndexFile(const QString& indexPath, QString* error)
{
    if (!m_market) {
        if (error) {
            *error = QStringLiteral("未配置模板集市");
        }
        showStatus(QStringLiteral("导入市场索引失败：未配置模板集市"), QStringLiteral("error"));
        return false;
    }
    if (m_busy) {
        if (error) {
            *error = QStringLiteral("正在处理其他操作，请稍候");
        }
        return false;
    }
    setBusy(true);
    QString err;
    const bool ok = m_market->importIndexFile(indexPath, &err);
    setBusy(false);
    if (!ok) {
        const QString message = orDash(err, QStringLiteral("未知错误"));
        if (error) {
            *error = message;
        }
        showSourceError(QStringLiteral("导入市场索引失败：%1").arg(message), 2, indexPath);
        refreshFromMarket();
        showStatus(QStringLiteral("导入市场索引失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    clearSourceError();
    refreshFromMarket();
    showStatus(QStringLiteral("已导入市场索引：%1（%2 个条目）")
                   .arg(orDash(m_market->sourceName(), QStringLiteral("索引")))
                   .arg(m_market->items().size()),
               QStringLiteral("success"));
    return true;
}

void TemplateMarketDialog::refresh()
{
    if (!m_market) {
        return;
    }
    if (m_market->sourceKind() == MarketSourceKind::None) {
        refreshFromMarket();
        showStatus(QStringLiteral("请先选择本地文件夹、导入市场索引或输入在线集市地址"),
                   QStringLiteral("info"));
        return;
    }
    if (m_busy) {
        return;
    }
    const int retryAction = m_market->sourceKind() == MarketSourceKind::LocalDirectory
        ? 1
        : (m_market->sourceKind() == MarketSourceKind::RemoteIndex ? 3 : 2);
    const QString retryPath = m_market->sourcePath();
    setBusy(true);
    QString err;
    const bool ok = m_market->refresh(&err);
    setBusy(false);
    if (!ok) {
        const QString message = orDash(err, QStringLiteral("未知错误"));
        showSourceError(QStringLiteral("刷新来源失败：%1").arg(message), retryAction,
                        retryPath);
        refreshFromMarket();
        showStatus(QStringLiteral("刷新来源失败：%1").arg(message), QStringLiteral("error"));
        return;
    }
    clearSourceError();
    refreshFromMarket();
    QString msg = QStringLiteral("已刷新来源：%1（%2 个模板包）")
                      .arg(orDash(m_market->sourceName(), QStringLiteral("当前来源")))
                      .arg(m_market->items().size());
    const QStringList warnings = m_market->sourceWarnings();
    if (!warnings.isEmpty()) {
        msg += QStringLiteral("；") + warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, warnings.isEmpty() ? QStringLiteral("success") : QStringLiteral("info"));
}

bool TemplateMarketDialog::loadRemoteIndex(const QUrl& url, QString* error)
{
    if (!m_market) {
        if (error) {
            *error = QStringLiteral("未配置模板集市");
        }
        showStatus(QStringLiteral("加载在线集市失败：未配置模板集市"), QStringLiteral("error"));
        return false;
    }
    if (m_busy) {
        if (error) {
            *error = QStringLiteral("正在处理其他操作，请稍候");
        }
        return false;
    }
    const QString urlText = url.toString(QUrl::RemoveFragment);
    setBusy(true);
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QString err;
    const bool ok = m_market->loadRemoteIndex(url, &err);
    setBusy(false);
    if (!ok) {
        const QString message = orDash(err, QStringLiteral("未知错误"));
        if (error) {
            *error = message;
        }
        showSourceError(QStringLiteral("加载在线集市失败：%1").arg(message), 3, urlText);
        refreshFromMarket();
        showStatus(QStringLiteral("加载在线集市失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    clearSourceError();
    refreshFromMarket();
    QString msg = QStringLiteral("已加载在线集市：%1（%2 个条目）")
                      .arg(orDash(m_market->sourceName(), QStringLiteral("在线集市")))
                      .arg(m_market->items().size());
    const QStringList warnings = m_market->sourceWarnings();
    if (!warnings.isEmpty()) {
        msg += QStringLiteral("；") + warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, warnings.isEmpty() ? QStringLiteral("success") : QStringLiteral("info"));
    return true;
}

bool TemplateMarketDialog::loadCachedRemoteIndex(const QUrl& url, QString* error)
{
    if (!m_market) {
        if (error) {
            *error = QStringLiteral("未配置模板集市");
        }
        return false;
    }
    if (m_busy) {
        if (error) {
            *error = QStringLiteral("正在处理其他操作，请稍候");
        }
        return false;
    }
    const QString urlText = url.toString(QUrl::RemoveFragment);
    setBusy(true);
    QString err;
    const bool ok = m_market->loadCachedRemoteIndex(url, &err);
    setBusy(false);
    if (!ok) {
        const QString message = orDash(err, QStringLiteral("离线缓存不可用"));
        if (error) {
            *error = message;
        }
        showSourceError(QStringLiteral("加载离线缓存失败：%1").arg(message), 3, urlText);
        refreshFromMarket();
        showStatus(QStringLiteral("加载离线缓存失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    clearSourceError();
    refreshFromMarket();
    showStatus(QStringLiteral("已载入离线缓存：%1（%2 个条目）")
                   .arg(orDash(m_market->sourceName(), QStringLiteral("在线集市")))
                   .arg(m_market->items().size()),
               QStringLiteral("info"));
    return true;
}

bool TemplateMarketDialog::clearRemoteCache(QString* error)
{
    if (!m_market) {
        if (error) {
            *error = QStringLiteral("未配置模板集市");
        }
        return false;
    }
    QString err;
    const bool ok = m_market->clearRemoteCache(&err);
    if (!ok) {
        if (error) {
            *error = orDash(err, QStringLiteral("未知错误"));
        }
        return false;
    }
    if (error) {
        error->clear();
    }
    updateSourceBar();
    showStatus(QStringLiteral("已清除网络缓存（已安装模板与登记保持不变）"),
               QStringLiteral("success"));
    return true;
}

MarketOperationResult TemplateMarketDialog::installItemById(const QString& itemId,
                                                            TemplateImportConflictPolicy policy,
                                                            bool confirmOverwrite)
{
    MarketOperationResult result;
    if (!m_market) {
        result.error = QStringLiteral("未配置模板集市");
        showStatus(QStringLiteral("安装失败：%1").arg(result.error), QStringLiteral("error"));
        return result;
    }
    if (m_busy) {
        result.error = QStringLiteral("正在处理其他操作，请稍候");
        return result;
    }
    setBusy(true);
    result = m_market->installItem(itemId, policy, confirmOverwrite);
    setBusy(false);
    if (!result.ok) {
        showStatus(QStringLiteral("安装失败：%1").arg(orDash(result.error, QStringLiteral("未知错误"))),
                   QStringLiteral("error"));
        return result;
    }
    m_selectedItemId = itemId;
    refreshFromMarket();
    selectItem(itemId);
    QString msg = QStringLiteral("已安装“%1”：新增 %2 条（重命名 %3），覆盖 %4 条，跳过 %5 条")
                      .arg(orDash(result.title, itemId))
                      .arg(result.imported)
                      .arg(result.renamed)
                      .arg(result.overwritten)
                      .arg(result.skipped);
    if (!result.warnings.isEmpty()) {
        msg += QStringLiteral("；") + result.warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, (result.renamed > 0 || result.skipped > 0 || result.overwritten > 0)
                        ? QStringLiteral("info")
                        : QStringLiteral("success"));
    return result;
}

MarketOperationResult TemplateMarketDialog::updateItemById(const QString& itemId,
                                                           TemplateImportConflictPolicy policy,
                                                           bool confirmOverwrite)
{
    MarketOperationResult result;
    if (!m_market) {
        result.error = QStringLiteral("未配置模板集市");
        showStatus(QStringLiteral("更新失败：%1").arg(result.error), QStringLiteral("error"));
        return result;
    }
    if (m_busy) {
        result.error = QStringLiteral("正在处理其他操作，请稍候");
        return result;
    }
    setBusy(true);
    result = m_market->updateItem(itemId, policy, confirmOverwrite);
    setBusy(false);
    if (!result.ok) {
        showStatus(QStringLiteral("更新失败：%1").arg(orDash(result.error, QStringLiteral("未知错误"))),
                   QStringLiteral("error"));
        return result;
    }
    m_selectedItemId = itemId;
    refreshFromMarket();
    selectItem(itemId);
    QString msg = QStringLiteral("已更新“%1”：覆盖 %2 条，新增 %3 条（重命名 %4），跳过 %5 条")
                      .arg(orDash(result.title, itemId))
                      .arg(result.overwritten)
                      .arg(result.imported)
                      .arg(result.renamed)
                      .arg(result.skipped);
    if (!result.warnings.isEmpty()) {
        msg += QStringLiteral("；") + result.warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, QStringLiteral("success"));
    return result;
}

MarketOperationResult TemplateMarketDialog::removeItemById(const QString& itemId,
                                                           bool removeTemplates)
{
    MarketOperationResult result;
    if (!m_market) {
        result.error = QStringLiteral("未配置模板集市");
        showStatus(QStringLiteral("移除失败：%1").arg(result.error), QStringLiteral("error"));
        return result;
    }
    if (m_busy) {
        result.error = QStringLiteral("正在处理其他操作，请稍候");
        return result;
    }
    setBusy(true);
    result = m_market->removeItem(itemId, removeTemplates);
    setBusy(false);
    if (!result.ok) {
        showStatus(QStringLiteral("移除失败：%1").arg(orDash(result.error, QStringLiteral("未知错误"))),
                   QStringLiteral("error"));
        return result;
    }
    m_selectedItemId = itemId;
    refreshFromMarket();
    selectItem(itemId);
    QString msg = QStringLiteral("已移除“%1”的安装登记：删除 %2 条模板，保留 %3 条本地修改")
                      .arg(orDash(result.title, itemId))
                      .arg(result.removedTemplates)
                      .arg(result.keptModifiedTemplates);
    if (!result.warnings.isEmpty()) {
        msg += QStringLiteral("；") + result.warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, result.keptModifiedTemplates > 0 ? QStringLiteral("info")
                                                     : QStringLiteral("success"));
    return result;
}

void TemplateMarketDialog::onPrimaryClicked()
{
    if (!m_market || m_busy || m_selectedItemId.isEmpty()) {
        return;
    }
    MarketItem item;
    if (!m_market->item(m_selectedItemId, &item)) {
        return;
    }
    const bool isUpdate = item.installed && item.updateAvailable;
    if (item.installed && !item.updateAvailable) {
        return;
    }
    TemplateImportConflictPolicy policy = conflictPolicy();
    bool confirmOverwrite = false;
    if (policy == TemplateImportConflictPolicy::Overwrite) {
        QString error;
        const MarketConflictSummary summary = m_market->previewConflicts(item.id, &error);
        if (!requestOverwriteConfirm(item, summary)) {
            showStatus(QStringLiteral("已取消覆盖操作"), QStringLiteral("info"));
            return;
        }
        confirmOverwrite = true;
    }
    if (isUpdate) {
        updateItemById(item.id, policy, confirmOverwrite);
    } else {
        installItemById(item.id, policy, confirmOverwrite);
    }
}

void TemplateMarketDialog::onRemoveClicked()
{
    if (!m_market || m_busy || m_selectedItemId.isEmpty()) {
        return;
    }
    MarketItem item;
    if (!m_market->item(m_selectedItemId, &item) || !item.installed) {
        return;
    }
    MarketInstalledRecord record;
    if (!m_market->installedRecord(item.id, &record)) {
        return;
    }
    if (!requestRemoveConfirm(item, record)) {
        showStatus(QStringLiteral("已取消移除"), QStringLiteral("info"));
        return;
    }
    removeItemById(item.id, true);
}

void TemplateMarketDialog::chooseTemplatePackage()
{
    QString start = QDir::homePath();
    if (m_market) {
        if (m_market->sourceKind() == MarketSourceKind::LocalDirectory) {
            start = m_market->sourcePath();
        } else if (m_market->sourceKind() == MarketSourceKind::IndexFile) {
            start = QFileInfo(m_market->sourcePath()).absolutePath();
        }
    }
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入模板包"), start,
        QStringLiteral("QingMo 模板包 (*.qingmo-template);;所有文件 (*)"));
    if (!path.isEmpty()) {
        promptImportTemplatePackage(path);
    }
}

void TemplateMarketDialog::promptImportTemplatePackage(const QString& path)
{
    TemplateSharePackage package;
    QString parseError;
    if (!TemplateStore::parseSharePackageFile(path, &package, &parseError)) {
        const QString message = QStringLiteral("解析模板包失败：%1").arg(
            orDash(parseError, QStringLiteral("未知错误")));
        showStatus(message, QStringLiteral("error"));
        return;
    }
    QSet<QString> existing;
    TemplateStore* store = m_market ? m_market->templateStore() : nullptr;
    if (store) {
        for (const SnippetTemplate& item : store->all()) {
            existing.insert(normalizedTemplateCategory(item.category) + QChar(0x1f)
                            + item.name.trimmed());
        }
    }
    int conflictCount = 0;
    QStringList conflictNames;
    for (const TemplateShareItem& share : package.templates) {
        const QString category = normalizedTemplateCategory(share.category);
        const QString name = share.name.trimmed();
        if (existing.contains(category + QChar(0x1f) + name)) {
            ++conflictCount;
            conflictNames.append(category + QStringLiteral(" / ") + name);
        }
    }
    TemplateImportConfirmDialog dialog(path, package, conflictCount, conflictNames, m_theme, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const TemplateImportConflictPolicy policy = dialog.policy();
    const bool confirmOverwrite = policy == TemplateImportConflictPolicy::Overwrite
        && dialog.overwriteConfirmed();
    QString error;
    importTemplatePackageFile(path, policy, confirmOverwrite, &error);
}

bool TemplateMarketDialog::importTemplatePackageFile(const QString& filePath,
                                                     TemplateImportConflictPolicy policy,
                                                     bool confirmOverwrite, QString* error)
{
    if (!m_market || !m_market->templateStore()) {
        const QString message = QStringLiteral("未配置模板存储");
        if (error) {
            *error = message;
        }
        showStatus(QStringLiteral("导入模板包失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    TemplateSharePackage package;
    QString parseError;
    if (!TemplateStore::parseSharePackageFile(filePath, &package, &parseError)) {
        const QString message = QStringLiteral("解析模板包失败：%1").arg(
            orDash(parseError, QStringLiteral("未知错误")));
        if (error) {
            *error = message;
        }
        showStatus(QStringLiteral("导入模板包失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    if (policy == TemplateImportConflictPolicy::Overwrite && !confirmOverwrite) {
        const QString message = QStringLiteral("覆盖本地同名模板需要显式确认");
        if (error) {
            *error = message;
        }
        showStatus(QStringLiteral("导入模板包失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    if (m_busy) {
        const QString message = QStringLiteral("正在处理其他操作，请稍候");
        if (error) {
            *error = message;
        }
        return false;
    }
    setBusy(true);
    TemplateStore* store = m_market->templateStore();
    QString importError;
    const TemplateImportResult importResult =
        store->importSharePackageFromFile(filePath, policy, &importError);
    if (!importResult.ok || !importError.isEmpty()) {
        setBusy(false);
        const QString message = QStringLiteral("导入模板包失败：%1")
                                    .arg(orDash(importResult.error.isEmpty() ? importError
                                                                              : importResult.error,
                                                QStringLiteral("未知错误")));
        if (error) {
            *error = message;
        }
        showStatus(message, QStringLiteral("error"));
        return false;
    }
    if (!store->filePath().isEmpty() && !store->save()) {
        const bool rolledBack = store->load();
        setBusy(false);
        const QString message = rolledBack
            ? QStringLiteral("模板写入磁盘失败，已回滚内存中的导入结果")
            : QStringLiteral("模板写入磁盘失败，无法从磁盘回滚，请重启应用检查模板");
        if (error) {
            *error = message;
        }
        showStatus(QStringLiteral("导入模板包失败：%1").arg(message), QStringLiteral("error"));
        return false;
    }
    setBusy(false);
    if (error) {
        error->clear();
    }
    refreshFromMarket();
    QString msg = QStringLiteral("已导入模板包“%1”：新增 %2 条（重命名 %3），覆盖 %4 条，跳过 %5 条")
                      .arg(orDash(QFileInfo(filePath).completeBaseName(), QStringLiteral("模板包")))
                      .arg(importResult.imported)
                      .arg(importResult.renamed)
                      .arg(importResult.overwritten)
                      .arg(importResult.skipped);
    if (!importResult.warnings.isEmpty()) {
        msg += QStringLiteral("；") + importResult.warnings.join(QStringLiteral("；"));
    }
    showStatus(msg, (importResult.renamed > 0 || importResult.skipped > 0
                     || importResult.overwritten > 0)
                        ? QStringLiteral("info")
                        : QStringLiteral("success"));
    return true;
}

void TemplateMarketDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    m_shownOnce = true;
    updateIcons();
    refreshFromMarket();
}

void TemplateMarketDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
    }
}

bool TemplateMarketDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (event && event->type() == QEvent::KeyPress && watched == m_list) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (m_primaryButton && m_primaryButton->isEnabled()) {
                onPrimaryClicked();
                keyEvent->accept();
                return true;
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

} // namespace qingmo
