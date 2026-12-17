// QingMo - 模板 / 代码片段管理对话框实现
#include "ui/templatedialog.h"

#include "knowledge/templatestore.h"
#include "ui/appicons.h"

#include <QAbstractButton>
#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

namespace qingmo {

namespace {

/** 将模板名称净化为可用作文件名的文本。 */
QString sanitizeFileName(const QString& raw)
{
    QString result = raw.trimmed();
    static const QString forbidden = QStringLiteral("\\/:*?\"<>|");
    for (int i = 0; i < result.size(); ++i) {
        const QChar ch = result.at(i);
        if (ch.unicode() < 0x20 || forbidden.contains(ch)) {
            result[i] = QLatin1Char('_');
        }
    }
    while (result.endsWith(QLatin1Char('.')) || result.endsWith(QLatin1Char(' '))) {
        result.chop(1);
    }
    return result.left(80);
}

/** 判断两组模板（按 all() 排序后）是否完全一致。 */
bool sameTemplateSet(const QVector<SnippetTemplate>& left,
                     const QVector<SnippetTemplate>& right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (int i = 0; i < left.size(); ++i) {
        const SnippetTemplate& a = left.at(i);
        const SnippetTemplate& b = right.at(i);
        if (a.id != b.id || a.name != b.name || a.category != b.category
            || a.content != b.content || a.description != b.description
            || a.updatedAtMs != b.updatedAtMs) {
            return false;
        }
    }
    return true;
}

/** 尽力恢复模板存储到导入前快照（仅使用公开 API，保留原 id 与时间戳）。 */
bool restoreStoreSnapshot(TemplateStore* store, const QVector<SnippetTemplate>& snapshot)
{
    if (!store) {
        return false;
    }
    bool ok = true;
    const QVector<SnippetTemplate> current = store->all();
    for (const SnippetTemplate& item : current) {
        if (!store->remove(item.id)) {
            ok = false;
        }
    }
    for (SnippetTemplate item : snapshot) {
        if (!store->add(&item)) {
            ok = false;
        }
    }
    return ok;
}

} // namespace

TemplateDialog::TemplateDialog(TemplateStore* store, QWidget* parent)
    : QDialog(parent)
{
    if (store) {
        store_ = store;
    } else {
        ownedStore_.reset(new TemplateStore(QString()));
        store_ = ownedStore_.get();
    }

    setObjectName(QStringLiteral("TemplateDialog"));
    setWindowTitle(QStringLiteral("模板与片段"));
    setAccessibleName(QStringLiteral("模板与片段"));
    resize(720, 480);
    setMinimumSize(640, 400);

    // 左侧：搜索框 + 模板列表
    searchEdit_ = new QLineEdit(this);
    searchEdit_->setObjectName(QStringLiteral("TemplateSearch"));
    searchEdit_->setPlaceholderText(QStringLiteral("搜索模板名称、分类或内容…"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setToolTip(QStringLiteral("按名称、分类、描述或内容筛选模板"));
    searchEdit_->setAccessibleName(QStringLiteral("搜索模板"));
    searchIconAction_ = searchEdit_->addAction(QIcon(), QLineEdit::LeadingPosition);

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("TemplateList"));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setAlternatingRowColors(false);
    list_->setTextElideMode(Qt::ElideRight);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setAccessibleName(QStringLiteral("模板列表"));
    list_->setAccessibleDescription(QStringLiteral("按分类与名称排序的模板和代码片段"));
    list_->setToolTip(QStringLiteral("选择模板后在右侧查看和编辑内容"));

    saveDocumentButton_ = new QPushButton(QStringLiteral("当前文档另存为模板…"), this);
    saveDocumentButton_->setObjectName(QStringLiteral("TemplateSaveDocumentButton"));
    saveDocumentButton_->setAccessibleName(QStringLiteral("当前文档另存为模板"));
    saveDocumentButton_->setToolTip(QStringLiteral("由编辑器传入当前文档标题与内容后可另存为模板"));
    saveDocumentButton_->setAutoDefault(false);
    saveDocumentButton_->setEnabled(false);

    auto* leftWidget = new QWidget(this);
    leftWidget->setMinimumWidth(200);
    auto* leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(8);
    leftLayout->addWidget(searchEdit_);
    leftLayout->addWidget(list_, 1);
    leftLayout->addWidget(saveDocumentButton_);

    // 右侧：名称 / 分类 / 描述 / 内容
    nameEdit_ = new QLineEdit(this);
    nameEdit_->setObjectName(QStringLiteral("TemplateNameEdit"));
    nameEdit_->setPlaceholderText(QStringLiteral("模板名称"));
    nameEdit_->setAccessibleName(QStringLiteral("模板名称"));
    nameEdit_->setToolTip(QStringLiteral("模板名称（同一分类下不可重名）"));
    categoryEdit_ = new QLineEdit(this);
    categoryEdit_->setObjectName(QStringLiteral("TemplateCategoryEdit"));
    categoryEdit_->setPlaceholderText(QStringLiteral("分类（如：模板 / 代码片段）"));
    categoryEdit_->setAccessibleName(QStringLiteral("模板分类"));
    categoryEdit_->setToolTip(QStringLiteral("模板所属分类，留空时按默认分类保存"));
    descriptionEdit_ = new QLineEdit(this);
    descriptionEdit_->setObjectName(QStringLiteral("TemplateDescriptionEdit"));
    descriptionEdit_->setPlaceholderText(QStringLiteral("简短描述（可选）"));
    descriptionEdit_->setAccessibleName(QStringLiteral("模板描述"));
    descriptionEdit_->setToolTip(QStringLiteral("模板的简短用途说明（可选）"));

    contentEdit_ = new QPlainTextEdit(this);
    contentEdit_->setObjectName(QStringLiteral("TemplateContentEdit"));
    contentEdit_->setPlaceholderText(QStringLiteral("模板内容…"));
    contentEdit_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    contentEdit_->setMinimumHeight(150);
    contentEdit_->setAccessibleName(QStringLiteral("模板内容"));
    contentEdit_->setToolTip(QStringLiteral("模板正文，支持 {{date}} / {{time}} / {{title}} / {{cursor}} / {{selection}}"));
    QFont monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    monoFont.setStyleHint(QFont::Monospace);
    contentEdit_->setFont(monoFont);

    auto* rightWidget = new QWidget(this);
    rightWidget->setMinimumWidth(360);
    auto* formLayout = new QFormLayout(rightWidget);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setHorizontalSpacing(10);
    formLayout->setVerticalSpacing(8);
    formLayout->setRowWrapPolicy(QFormLayout::DontWrapRows);
    formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    formLayout->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    formLayout->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    formLayout->addRow(QStringLiteral("名称"), nameEdit_);
    formLayout->addRow(QStringLiteral("分类"), categoryEdit_);
    formLayout->addRow(QStringLiteral("描述"), descriptionEdit_);
    formLayout->addRow(QStringLiteral("内容"), contentEdit_);

    auto* contentLayout = new QHBoxLayout;
    contentLayout->setSpacing(14);
    contentLayout->addWidget(leftWidget, 2);
    contentLayout->addWidget(rightWidget, 3);

    // 窗内标题与副标题：保持既有窗口尺寸与控件对象名不变
    auto* titleLabel = new QLabel(QStringLiteral("模板与片段"), this);
    titleLabel->setObjectName(QStringLiteral("TemplateTitleLabel"));
    titleLabel->setAccessibleName(QStringLiteral("模板与片段"));
    auto* subtitleLabel = new QLabel(
        QStringLiteral("管理、复用与分享 Markdown 模板；支持变量、光标与选区占位符"), this);
    subtitleLabel->setObjectName(QStringLiteral("TemplateSubtitleLabel"));
    subtitleLabel->setAccessibleName(QStringLiteral("模板与片段说明"));
    auto* headerLayout = new QVBoxLayout;
    headerLayout->setContentsMargins(2, 0, 2, 0);
    headerLayout->setSpacing(2);
    headerLayout->addWidget(titleLabel);
    headerLayout->addWidget(subtitleLabel);

    // 底部变量提示与操作按钮
    auto* hintLabel = new QLabel(QStringLiteral("支持 {{date}} / {{time}} / {{title}} / {{cursor}} / {{selection}}"), this);
    hintLabel->setObjectName(QStringLiteral("TemplateHintLabel"));
    hintLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("TemplateStatusLabel"));
    statusLabel_->setWordWrap(true);
    statusLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    statusLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    statusLabel_->setAccessibleName(QStringLiteral("模板操作状态"));

    auto* hintLayout = new QHBoxLayout;
    hintLayout->setContentsMargins(0, 0, 0, 0);
    hintLayout->setSpacing(12);
    hintLayout->addWidget(hintLabel);

    importButton_ = new QPushButton(QStringLiteral("导入分享包…"), this);
    importButton_->setObjectName(QStringLiteral("TemplateImportButton"));
    importButton_->setToolTip(QStringLiteral("从 .qingmo-template 分享包导入模板，可选择同名冲突处理方式"));
    importButton_->setAccessibleName(QStringLiteral("导入模板分享包"));
    importButton_->setAutoDefault(false);
    exportButton_ = new QPushButton(QStringLiteral("导出分享包…"), this);
    exportButton_->setObjectName(QStringLiteral("TemplateExportButton"));
    exportButton_->setToolTip(QStringLiteral("将当前选中的模板（未选中则全部）导出为 .qingmo-template 分享包"));
    exportButton_->setAccessibleName(QStringLiteral("导出模板分享包"));
    exportButton_->setAutoDefault(false);
    hintLayout->addWidget(importButton_);
    hintLayout->addWidget(exportButton_);
    hintLayout->addWidget(statusLabel_, 1);

    newButton_ = new QPushButton(QStringLiteral("新建"), this);
    newButton_->setObjectName(QStringLiteral("TemplateNewButton"));
    newButton_->setAccessibleName(QStringLiteral("新建模板"));
    newButton_->setToolTip(QStringLiteral("清空右侧编辑区，新建一个模板草稿"));
    deleteButton_ = new QPushButton(QStringLiteral("删除"), this);
    deleteButton_->setObjectName(QStringLiteral("TemplateDeleteButton"));
    deleteButton_->setAccessibleName(QStringLiteral("删除选中的模板"));
    deleteButton_->setToolTip(QStringLiteral("删除当前选中的模板（会先确认）"));
    saveButton_ = new QPushButton(QStringLiteral("保存"), this);
    saveButton_->setObjectName(QStringLiteral("TemplateSaveButton"));
    saveButton_->setAccessibleName(QStringLiteral("保存模板"));
    saveButton_->setToolTip(QStringLiteral("保存当前编辑的模板到列表与配置文件"));
    wrapButton_ = new QPushButton(QStringLiteral("用模板包裹选区"), this);
    wrapButton_->setObjectName(QStringLiteral("TemplateWrapSelectionButton"));
    wrapButton_->setAccessibleName(QStringLiteral("用模板包裹选区"));
    wrapButton_->setToolTip(QStringLiteral("使用当前模板包裹编辑器中选中的文本；未传入选区时按普通插入处理"));
    insertButton_ = new QPushButton(QStringLiteral("插入到编辑器"), this);
    insertButton_->setObjectName(QStringLiteral("TemplateInsertButton"));
    insertButton_->setAccessibleName(QStringLiteral("插入模板到编辑器"));
    insertButton_->setToolTip(QStringLiteral("展开日期/时间/标题/光标/选区占位符后插入当前文档"));
    closeButton_ = new QPushButton(QStringLiteral("关闭"), this);
    closeButton_->setObjectName(QStringLiteral("TemplateCloseButton"));
    closeButton_->setAccessibleName(QStringLiteral("关闭模板窗口"));
    closeButton_->setToolTip(QStringLiteral("关闭模板与片段窗口 (Esc)"));

    for (QPushButton* button : {newButton_,
                                deleteButton_,
                                saveButton_,
                                wrapButton_,
                                insertButton_,
                                closeButton_,
                                saveDocumentButton_}) {
        button->setAutoDefault(false);
    }
    insertButton_->setDefault(true);

    auto* buttonLayout = new QHBoxLayout;
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(6);
    buttonLayout->addWidget(newButton_);
    buttonLayout->addWidget(deleteButton_);
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(saveButton_);
    buttonLayout->addWidget(wrapButton_);
    buttonLayout->addWidget(insertButton_);
    buttonLayout->addWidget(closeButton_);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);
    rootLayout->addLayout(headerLayout);
    rootLayout->addLayout(contentLayout, 1);
    rootLayout->addLayout(hintLayout);
    rootLayout->addLayout(buttonLayout);

    connect(searchEdit_, &QLineEdit::textChanged, this, [this](const QString&) {
        refresh();
    });
    connect(list_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* current, QListWidgetItem*) {
                if (updatingSelection_ || !current) {
                    return;
                }
                const QString id = current->data(Qt::UserRole).toString();
                if (!id.isEmpty()) {
                    currentId_ = id;
                    loadTemplateIntoEditor(id);
                    showStatus(QString());
                }
            });
    connect(newButton_, &QPushButton::clicked, this, [this]() { onNewClicked(); });
    connect(deleteButton_, &QPushButton::clicked, this, [this]() { onDeleteClicked(); });
    connect(importButton_, &QPushButton::clicked, this, [this]() { onImportClicked(); });
    connect(exportButton_, &QPushButton::clicked, this, [this]() { onExportClicked(); });
    connect(saveDocumentButton_, &QPushButton::clicked, this, [this]() { onSaveDocumentClicked(); });
    connect(saveButton_, &QPushButton::clicked, this, [this]() { onSaveClicked(); });
    connect(wrapButton_, &QPushButton::clicked, this, [this]() { onWrapSelectionClicked(); });
    connect(insertButton_, &QPushButton::clicked, this, [this]() { onInsertClicked(); });
    connect(closeButton_, &QPushButton::clicked, this, [this]() { reject(); });

    setTabOrder(searchEdit_, list_);
    setTabOrder(list_, saveDocumentButton_);
    setTabOrder(saveDocumentButton_, nameEdit_);
    setTabOrder(nameEdit_, categoryEdit_);
    setTabOrder(categoryEdit_, descriptionEdit_);
    setTabOrder(descriptionEdit_, contentEdit_);
    setTabOrder(contentEdit_, importButton_);
    setTabOrder(importButton_, exportButton_);
    setTabOrder(exportButton_, newButton_);
    setTabOrder(newButton_, deleteButton_);
    setTabOrder(deleteButton_, saveButton_);
    setTabOrder(saveButton_, wrapButton_);
    setTabOrder(wrapButton_, insertButton_);
    setTabOrder(insertButton_, closeButton_);

    updateIcons();
    refresh();
}

TemplateDialog::~TemplateDialog() = default;

void TemplateDialog::refresh()
{
    const QString keepId = currentId_;
    rebuildList();

    if (!keepId.isEmpty()) {
        QListWidgetItem* keptItem = nullptr;
        for (int row = 0; row < list_->count(); ++row) {
            QListWidgetItem* item = list_->item(row);
            if (item->data(Qt::UserRole).toString() == keepId) {
                keptItem = item;
                break;
            }
        }
        if (keptItem) {
            updatingSelection_ = true;
            list_->setCurrentItem(keptItem);
            updatingSelection_ = false;
            currentId_ = keepId;
            loadTemplateIntoEditor(keepId);
            return;
        }
        currentId_.clear();
    }

    if (list_->count() > 0) {
        updatingSelection_ = true;
        list_->setCurrentRow(0);
        updatingSelection_ = false;
        const QString firstId = list_->item(0)->data(Qt::UserRole).toString();
        currentId_ = firstId;
        loadTemplateIntoEditor(firstId);
    } else {
        currentId_.clear();
        clearEditorForNew();
    }
}

void TemplateDialog::rebuildList()
{
    const QString filter = searchEdit_ ? searchEdit_->text().trimmed() : QString();
    const QVector<SnippetTemplate> items = store_ ? store_->all() : QVector<SnippetTemplate>();

    updatingSelection_ = true;
    list_->clear();
    for (const SnippetTemplate& item : items) {
        if (!filter.isEmpty()) {
            const bool matched = item.name.contains(filter, Qt::CaseInsensitive)
                || item.category.contains(filter, Qt::CaseInsensitive)
                || item.description.contains(filter, Qt::CaseInsensitive)
                || item.content.contains(filter, Qt::CaseInsensitive);
            if (!matched) {
                continue;
            }
        }
        auto* listItem = new QListWidgetItem(item.name, list_);
        listItem->setData(Qt::UserRole, item.id);
        listItem->setData(Qt::UserRole + 1, item.category);
        QString toolTip = item.category;
        if (!item.description.isEmpty()) {
            toolTip += QStringLiteral("\n") + item.description;
        }
        listItem->setToolTip(toolTip);
    }
    updatingSelection_ = false;
}

void TemplateDialog::loadTemplateIntoEditor(const QString& id)
{
    const SnippetTemplate* item = store_ ? store_->find(id) : nullptr;
    if (!item) {
        return;
    }
    nameEdit_->setText(item->name);
    categoryEdit_->setText(item->category);
    descriptionEdit_->setText(item->description);
    contentEdit_->setPlainText(item->content);
}

void TemplateDialog::clearEditorForNew()
{
    nameEdit_->clear();
    categoryEdit_->clear();
    descriptionEdit_->clear();
    contentEdit_->clear();
}

void TemplateDialog::showStatus(const QString& message, bool error)
{
    if (!statusLabel_) {
        return;
    }
    statusLabel_->setText(message);
    const QString tone = message.isEmpty() ? QString()
                                           : (error ? QStringLiteral("error")
                                                    : QStringLiteral("info"));
    if (statusLabel_->property("tone").toString() != tone) {
        statusLabel_->setProperty("tone", tone);
        statusLabel_->style()->unpolish(statusLabel_);
        statusLabel_->style()->polish(statusLabel_);
    }
}

void TemplateDialog::onNewClicked()
{
    currentId_.clear();
    updatingSelection_ = true;
    list_->setCurrentRow(-1);
    updatingSelection_ = false;
    clearEditorForNew();
    showStatus(QString());
    nameEdit_->setFocus();
}

void TemplateDialog::onDeleteClicked()
{
    if (!store_) {
        return;
    }
    if (currentId_.isEmpty()) {
        showStatus(QStringLiteral("请先选择要删除的模板"), true);
        return;
    }
    const SnippetTemplate* existing = store_->find(currentId_);
    if (!existing) {
        showStatus(QStringLiteral("未找到要删除的模板"), true);
        return;
    }
    const QString name = existing->name;
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this,
        QStringLiteral("删除模板"),
        QStringLiteral("确定删除模板“%1”吗？").arg(name),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    store_->remove(currentId_);
    const bool needsSave = !store_->filePath().isEmpty();
    const bool saved = !needsSave || store_->save();
    currentId_.clear();
    refresh();
    if (saved) {
        showStatus(QStringLiteral("已删除"));
    } else {
        showStatus(QStringLiteral("已从内存删除，但写入模板文件失败"), true);
    }
}

void TemplateDialog::onSaveClicked()
{
    if (!store_) {
        return;
    }
    const QString name = nameEdit_->text().trimmed();
    const QString category = categoryEdit_->text().trimmed();
    const QString description = descriptionEdit_->text().trimmed();
    const QString content = contentEdit_->toPlainText();

    QString error;
    QString savedId = currentId_;
    if (currentId_.isEmpty()) {
        SnippetTemplate item;
        item.name = name;
        item.category = category;
        item.description = description;
        item.content = content;
        if (!store_->add(&item, &error)) {
            showStatus(error, true);
            return;
        }
        savedId = item.id;
    } else {
        const SnippetTemplate* existing = store_->find(currentId_);
        if (!existing) {
            showStatus(QStringLiteral("未找到要更新的模板"), true);
            return;
        }
        SnippetTemplate item = *existing;
        item.name = name;
        item.category = category;
        item.description = description;
        item.content = content;
        item.updatedAtMs = QDateTime::currentMSecsSinceEpoch();
        if (!store_->update(item, &error)) {
            showStatus(error, true);
            return;
        }
        savedId = item.id;
    }

    QString status = QStringLiteral("已保存");
    bool saveFailed = false;
    if (!store_->filePath().isEmpty() && !store_->save()) {
        status = QStringLiteral("模板已保存到内存，但写入文件失败");
        saveFailed = true;
    }
    currentId_ = savedId;
    refresh();
    showStatus(status, saveFailed);
}

void TemplateDialog::onInsertClicked()
{
    const ExpandedTemplate expanded = expandCurrentTemplate(QString());
    // 先发带光标偏移的新信号，再发兼容旧信号；主窗口据此去重避免重复插入
    emit insertTemplateRequested(expanded.text, expanded.cursorOffset);
    emit insertRequested(expanded.text);
    accept();
}

void TemplateDialog::setSourceDocument(const QString& title, const QString& content)
{
    sourceTitle_ = title.trimmed();
    sourceContent_ = content;
    hasSourceDocument_ = !title.trimmed().isEmpty() || !content.isEmpty();
    updateSaveDocumentButton();
}

bool TemplateDialog::hasSourceDocument() const
{
    return hasSourceDocument_;
}

QString TemplateDialog::sourceTitle() const
{
    return sourceTitle_;
}

QString TemplateDialog::sourceContent() const
{
    return sourceContent_;
}

QString TemplateDialog::uniqueTemplateName(const QString& baseName, const QString& category) const
{
    const QString trimmedBase = baseName.trimmed();
    const QString effectiveCategory = category.trimmed().isEmpty() ? QStringLiteral("模板")
                                                                   : category.trimmed();
    QStringList existingNames;
    if (store_) {
        const QVector<SnippetTemplate> items = store_->all();
        for (const SnippetTemplate& item : items) {
            if (item.category == effectiveCategory) {
                existingNames.append(item.name);
            }
        }
    }
    const auto taken = [&existingNames](const QString& candidate) {
        return existingNames.contains(candidate);
    };
    if (!taken(trimmedBase)) {
        return trimmedBase;
    }
    for (int suffix = 2; suffix <= 1000; ++suffix) {
        const QString tail = QStringLiteral(" (%1)").arg(suffix);
        const int maxBase = qMax(1, TemplateStore::kMaxShareNameChars - tail.size());
        const QString candidate = trimmedBase.left(maxBase) + tail;
        if (!taken(candidate)) {
            return candidate;
        }
    }
    return trimmedBase;
}

bool TemplateDialog::saveSourceDocumentAsTemplate(const QString& name,
                                                  const QString& category,
                                                  const QString& description,
                                                  QString* error)
{
    auto fail = [this, error](const QString& message) {
        if (error) {
            *error = message;
        }
        showStatus(message, true);
        return false;
    };
    if (!store_) {
        return fail(QStringLiteral("模板存储不可用"));
    }
    if (!hasSourceDocument_) {
        return fail(QStringLiteral("未设置当前文档，无法另存为模板"));
    }
    if (sourceContent_.trimmed().isEmpty()) {
        return fail(QStringLiteral("当前文档内容不能为空，无法另存为模板"));
    }

    QString baseName = name.trimmed();
    if (baseName.isEmpty()) {
        baseName = sourceTitle_.trimmed();
    }
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("未命名文档");
    }
    const QString effectiveCategory = category.trimmed().isEmpty() ? QStringLiteral("模板")
                                                                   : category.trimmed();
    const QString effectiveDescription = description.trimmed().isEmpty()
        ? QStringLiteral("来自当前文档")
        : description.trimmed();
    const QString finalName = uniqueTemplateName(baseName, effectiveCategory);

    QString saveError;
    if (!store_->saveDocumentAsTemplate(finalName,
                                        sourceContent_,
                                        effectiveCategory,
                                        effectiveDescription,
                                        &saveError)) {
        return fail(saveError.isEmpty() ? QStringLiteral("另存为模板失败") : saveError);
    }

    const QVector<SnippetTemplate> items = store_->all();
    for (const SnippetTemplate& item : items) {
        if (item.category == effectiveCategory && item.name == finalName) {
            currentId_ = item.id;
            break;
        }
    }
    refresh();
    showStatus(QStringLiteral("已将当前文档另存为模板「%1」").arg(finalName));
    if (error) {
        error->clear();
    }
    return true;
}

void TemplateDialog::setEditorSelection(const QString& selection)
{
    editorSelection_ = selection;
    if (wrapButton_) {
        wrapButton_->setToolTip(editorSelection_.isEmpty()
                                    ? QStringLiteral("未传入选区文本时按普通插入处理")
                                    : QStringLiteral("使用当前模板包裹编辑器选中的文本"));
    }
}

QString TemplateDialog::editorSelection() const
{
    return editorSelection_;
}

void TemplateDialog::setDarkTheme(bool dark)
{
    darkTheme_ = dark;
    updateIcons();
}

ExpandedTemplate TemplateDialog::expandCurrentTemplate(const QString& selection) const
{
    const QString content = contentEdit_ ? contentEdit_->toPlainText() : QString();
    return TemplateStore::expandTemplate(content, sourceTitle_, selection);
}

void TemplateDialog::updateSaveDocumentButton()
{
    if (!saveDocumentButton_) {
        return;
    }
    saveDocumentButton_->setEnabled(hasSourceDocument_);
    saveDocumentButton_->setToolTip(
        hasSourceDocument_
            ? QStringLiteral("将当前文档内容另存为模板（同分类重名时自动追加序号）")
            : QStringLiteral("由编辑器传入当前文档标题与内容后可另存为模板"));
}

void TemplateDialog::onSaveDocumentClicked()
{
    if (!hasSourceDocument_) {
        showStatus(QStringLiteral("未设置当前文档，无法另存为模板"), true);
        return;
    }
    if (sourceContent_.trimmed().isEmpty()) {
        showStatus(QStringLiteral("当前文档内容不能为空，无法另存为模板"), true);
        return;
    }

    QString name;
    QString category;
    QString description;
    if (currentId_.isEmpty()) {
        // 新建草稿态优先采用用户正在填写的元信息
        name = nameEdit_->text();
        category = categoryEdit_->text();
        description = descriptionEdit_->text();
    }
    QString error;
    saveSourceDocumentAsTemplate(name, category, description, &error);
}

void TemplateDialog::onWrapSelectionClicked()
{
    if (editorSelection_.isEmpty()) {
        onInsertClicked();
        return;
    }
    const ExpandedTemplate expanded = expandCurrentTemplate(editorSelection_);
    emit wrapSelectionRequested(expanded.text, expanded.cursorOffset);
    accept();
}

bool TemplateDialog::exportShareToFile(const QString& filePath, bool selectedOnly, QString* error)
{
    auto fail = [this, error](const QString& message) {
        if (error) {
            *error = message;
        }
        showStatus(message, true);
        return false;
    };
    if (!store_) {
        return fail(QStringLiteral("模板存储不可用"));
    }
    if (filePath.trimmed().isEmpty()) {
        return fail(QStringLiteral("分享包文件路径为空"));
    }
    QStringList ids;
    bool exportingSelected = false;
    if (selectedOnly && !currentId_.isEmpty() && store_->find(currentId_) != nullptr) {
        ids.append(currentId_);
        exportingSelected = true;
    }
    QString exportError;
    if (!store_->exportSharePackageToFile(filePath, ids, &exportError)) {
        return fail(exportError.isEmpty() ? QStringLiteral("导出分享包失败") : exportError);
    }
    const int exportedCount = exportingSelected ? 1 : store_->all().size();
    showStatus(QStringLiteral("已导出 %1 个模板到 %2")
                   .arg(qMax(0, exportedCount))
                   .arg(QFileInfo(filePath).fileName()));
    if (error) {
        error->clear();
    }
    return true;
}

TemplateImportResult TemplateDialog::importShareFromFile(
    const QString& filePath,
    TemplateImportConflictPolicy policy,
    QString* error)
{
    TemplateImportResult result;
    auto failBeforeImport = [this, error](const QString& message) {
        TemplateImportResult failed;
        failed.ok = false;
        failed.error = message;
        if (error) {
            *error = message;
        }
        showStatus(message, true);
        return failed;
    };
    if (!store_) {
        return failBeforeImport(QStringLiteral("模板存储不可用"));
    }
    if (filePath.trimmed().isEmpty()) {
        return failBeforeImport(QStringLiteral("分享包文件路径为空"));
    }

    const QVector<SnippetTemplate> before = store_->all();
    QString importError;
    result = store_->importSharePackageFromFile(filePath, policy, &importError);
    if (!result.ok) {
        if (result.error.isEmpty()) {
            result.error = importError.isEmpty() ? QStringLiteral("导入分享包失败") : importError;
        }
        bool rolledBack = true;
        if (!sameTemplateSet(before, store_->all())) {
            rolledBack = restoreStoreSnapshot(store_, before);
            if (rolledBack) {
                result.error += QStringLiteral("（已撤销本次部分导入）");
            }
        }
        if (!rolledBack) {
            refresh();
        }
        if (error) {
            *error = result.error;
        }
        showStatus(result.error, true);
        return result;
    }

    if (!store_->filePath().isEmpty() && !store_->save()) {
        const bool mutated = !sameTemplateSet(before, store_->all());
        bool rolledBack = true;
        if (mutated) {
            rolledBack = restoreStoreSnapshot(store_, before);
        }
        result.ok = false;
        result.error = rolledBack
            ? QStringLiteral("导入已取消：写入模板文件失败（%1），内存状态已恢复")
                  .arg(store_->filePath())
            : QStringLiteral("写入模板文件失败（%1），且未能完全恢复内存状态，请检查模板列表")
                  .arg(store_->filePath());
        if (!rolledBack) {
            refresh();
        }
        if (error) {
            *error = result.error;
        }
        showStatus(result.error, true);
        return result;
    }

    const QString summary = QStringLiteral("导入完成：导入 %1 个，重命名 %2 个，覆盖 %3 个，跳过 %4 个")
                                .arg(result.imported)
                                .arg(result.renamed)
                                .arg(result.overwritten)
                                .arg(result.skipped);
    refresh();
    showStatus(summary);
    if (error) {
        error->clear();
    }
    return result;
}

void TemplateDialog::onExportClicked()
{
    if (!store_) {
        return;
    }
    if (store_->all().isEmpty()) {
        showStatus(QStringLiteral("没有可导出的模板"), true);
        return;
    }
    QString suggestedName;
    if (!currentId_.isEmpty()) {
        if (const SnippetTemplate* selected = store_->find(currentId_)) {
            suggestedName = sanitizeFileName(selected->name);
        }
    }
    if (suggestedName.isEmpty()) {
        suggestedName = QStringLiteral("qingmo-templates");
    }
    QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!store_->filePath().isEmpty()) {
        startDir = QFileInfo(store_->filePath()).absolutePath();
    }
    if (startDir.isEmpty()) {
        startDir = QDir::homePath();
    }
    const QString suggested = QDir(startDir).filePath(suggestedName + QStringLiteral(".qingmo-template"));
    QString filePath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出分享包"),
        suggested,
        QStringLiteral("QingMo 模板分享包 (*.qingmo-template);;所有文件 (*)"));
    if (filePath.isEmpty()) {
        return;
    }
    if (QFileInfo(filePath).suffix().isEmpty()) {
        filePath += QStringLiteral(".qingmo-template");
    }
    QString error;
    if (!exportShareToFile(filePath, true, &error)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), error);
    }
}

void TemplateDialog::onImportClicked()
{
    if (!store_) {
        return;
    }
    QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!store_->filePath().isEmpty()) {
        startDir = QFileInfo(store_->filePath()).absolutePath();
    }
    if (startDir.isEmpty()) {
        startDir = QDir::homePath();
    }
    const QString filePath = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("导入分享包"),
        startDir,
        QStringLiteral("QingMo 模板分享包 (*.qingmo-template);;所有文件 (*)"));
    if (filePath.isEmpty()) {
        return;
    }

    TemplateSharePackage package;
    QString parseError;
    if (!TemplateStore::parseSharePackageFile(filePath, &package, &parseError)) {
        const QString message = parseError.isEmpty() ? QStringLiteral("分享包解析失败") : parseError;
        showStatus(message, true);
        QMessageBox::warning(this, QStringLiteral("导入失败"), message);
        return;
    }

    const QVector<SnippetTemplate> existing = store_->all();
    int conflictCount = 0;
    for (const TemplateShareItem& share : package.templates) {
        const QString name = share.name.trimmed();
        const QString category = share.category.trimmed().isEmpty()
            ? QStringLiteral("模板")
            : share.category.trimmed();
        bool conflicted = false;
        for (const SnippetTemplate& item : existing) {
            if (item.name == name && item.category == category) {
                conflicted = true;
                break;
            }
        }
        if (conflicted) {
            ++conflictCount;
        }
    }

    QStringList lines;
    lines << QStringLiteral("分享包包含 %1 个模板：").arg(package.templates.size());
    const int kMaxListed = 8;
    for (int i = 0; i < package.templates.size() && i < kMaxListed; ++i) {
        const TemplateShareItem& share = package.templates.at(i);
        const QString category = share.category.trimmed().isEmpty()
            ? QStringLiteral("模板")
            : share.category.trimmed();
        lines << QStringLiteral("  • %1（%2）").arg(share.name, category);
    }
    if (package.templates.size() > kMaxListed) {
        lines << QStringLiteral("  … 另有 %1 个模板").arg(package.templates.size() - kMaxListed);
    }
    lines << QString();
    if (conflictCount > 0) {
        lines << QStringLiteral("其中 %1 个与本地模板同名，请选择冲突处理方式：").arg(conflictCount);
    } else {
        lines << QStringLiteral("与本地模板无同名冲突，请选择导入方式：");
    }

    QMessageBox box(QMessageBox::Question,
                    QStringLiteral("导入模板分享包"),
                    lines.join(QLatin1Char('\n')),
                    QMessageBox::NoButton,
                    this);
    QPushButton* renameBtn = box.addButton(QStringLiteral("重命名冲突（推荐）"), QMessageBox::AcceptRole);
    QPushButton* skipBtn = box.addButton(QStringLiteral("跳过同名"), QMessageBox::ActionRole);
    QPushButton* overwriteBtn = box.addButton(QStringLiteral("覆盖同名"), QMessageBox::DestructiveRole);
    QPushButton* cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(renameBtn);
    box.setEscapeButton(cancelBtn);
    box.exec();

    TemplateImportConflictPolicy policy = TemplateImportConflictPolicy::Rename;
    const QAbstractButton* clicked = box.clickedButton();
    if (!clicked || clicked == cancelBtn) {
        return;
    }
    if (clicked == skipBtn) {
        policy = TemplateImportConflictPolicy::Skip;
    } else if (clicked == overwriteBtn) {
        policy = TemplateImportConflictPolicy::Overwrite;
    } else if (clicked == renameBtn) {
        policy = TemplateImportConflictPolicy::Rename;
    } else {
        return;
    }

    QString importError;
    const TemplateImportResult result = importShareFromFile(filePath, policy, &importError);
    if (!result.ok) {
        QMessageBox::warning(this,
                             QStringLiteral("导入失败"),
                             importError.isEmpty() ? result.error : importError);
    }
}

void TemplateDialog::updateIcons()
{
    const QColor searchColor = [this]() {
        QColor color = palette().color(QPalette::WindowText);
        if (!color.isValid()) {
            color = QColor(Qt::black);
        }
        color.setAlpha(160);
        return color;
    }();
    if (searchIconAction_) {
        searchIconAction_->setIcon(makeAppIcon(AppIcon::Search, searchColor));
    }

    auto buttonColor = [](QPushButton* button, const QColor& fallback) {
        if (!button) {
            return fallback;
        }
        QColor color = button->palette().color(QPalette::ButtonText);
        if (!color.isValid()) {
            color = button->palette().color(QPalette::WindowText);
        }
        return color.isValid() ? color : fallback;
    };
    const QColor fallback = palette().color(QPalette::WindowText);
    if (newButton_) {
        newButton_->setIcon(makeAppIcon(AppIcon::New, buttonColor(newButton_, fallback)));
    }
    if (deleteButton_) {
        deleteButton_->setIcon(makeAppIcon(AppIcon::Delete, buttonColor(deleteButton_, fallback)));
    }
    if (importButton_) {
        importButton_->setIcon(makeAppIcon(AppIcon::Open, buttonColor(importButton_, fallback)));
    }
    if (exportButton_) {
        exportButton_->setIcon(makeAppIcon(AppIcon::Export, buttonColor(exportButton_, fallback)));
    }
    if (saveButton_) {
        saveButton_->setIcon(makeAppIcon(AppIcon::Save, buttonColor(saveButton_, fallback)));
    }
    if (insertButton_) {
        insertButton_->setIcon(makeAppIcon(AppIcon::Template, buttonColor(insertButton_, fallback)));
    }
    if (closeButton_) {
        closeButton_->setIcon(makeAppIcon(AppIcon::Close, buttonColor(closeButton_, fallback)));
    }
}

void TemplateDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
        // 切换样式表时部分子控件可能尚未完成 polish，下一轮事件循环再按稳定调色板刷新图标。
        QTimer::singleShot(0, this, [this]() { updateIcons(); });
    }
}

void TemplateDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateIcons();
}

} // namespace qingmo
