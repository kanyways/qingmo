// QingMo - 合并 Markdown 文档对话框实现
#include "ui/mergedocumentsdialog.h"

#include "core/textfile.h"
#include "ui/doctoolstyle.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace qingmo {

namespace {

QString formatListSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
    }
    return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
}

QLabel* makeLabel(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    if (role) {
        label->setProperty("role", QString::fromLatin1(role));
    }
    return label;
}

} // namespace

MergeDocumentsDialog::MergeDocumentsDialog(const Theme& theme, QWidget* parent)
    : QDialog(parent)
    , theme_(theme)
{
    setObjectName(QStringLiteral("MergeDocumentsDialog"));
    setWindowTitle(QStringLiteral("合并 Markdown 文档"));
    setModal(true);
    setMinimumSize(640, 440);
    resize(760, 560);
    buildUi();
    applyThemeStyle();
}

MergeDocumentsDialog::~MergeDocumentsDialog() = default;

void MergeDocumentsDialog::setTheme(const Theme& theme)
{
    theme_ = theme;
    applyThemeStyle();
}

void MergeDocumentsDialog::buildUi()
{
    setAccessibleName(QStringLiteral("合并 Markdown 文档"));
    setAccessibleDescription(QStringLiteral("按列表顺序合并多个 Markdown 文档，生成新的 Markdown 文件"));

    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(8);

    // 标题区
    QVBoxLayout* headerLayout = new QVBoxLayout();
    headerLayout->setContentsMargins(2, 0, 2, 0);
    headerLayout->setSpacing(2);
    auto* titleLabel = makeLabel(QStringLiteral("合并 Markdown 文档"), "title", this);
    titleLabel->setObjectName(QStringLiteral("MergeTitleLabel"));
    auto* subtitleLabel = makeLabel(
        QStringLiteral("按列表顺序合并多个 Markdown 文档，结果写入新文件，不修改源文档。"), "muted", this);
    subtitleLabel->setObjectName(QStringLiteral("MergeSubtitleLabel"));
    subtitleLabel->setWordWrap(true);
    headerLayout->addWidget(titleLabel);
    headerLayout->addWidget(subtitleLabel);
    root->addLayout(headerLayout);

    // 文件列表卡片
    auto* fileCard = new QFrame(this);
    fileCard->setObjectName(QStringLiteral("MergeFileCard"));
    fileCard->setProperty("card", true);
    QVBoxLayout* fileLayout = new QVBoxLayout(fileCard);
    fileLayout->setContentsMargins(10, 10, 10, 10);
    fileLayout->setSpacing(6);

    QHBoxLayout* listHeader = new QHBoxLayout();
    listHeader->setContentsMargins(2, 0, 2, 0);
    listHeader->setSpacing(8);
    auto* listTitle = makeLabel(QStringLiteral("待合并文档（按顺序）"), "section", fileCard);
    countLabel_ = makeLabel(QString(), "muted", fileCard);
    countLabel_->setObjectName(QStringLiteral("MergeCountLabel"));
    listHeader->addWidget(listTitle);
    listHeader->addStretch(1);
    listHeader->addWidget(countLabel_);
    fileLayout->addLayout(listHeader);

    fileList_ = new QTreeWidget(fileCard);
    fileList_->setObjectName(QStringLiteral("MergeFileList"));
    fileList_->setColumnCount(2);
    fileList_->setHeaderLabels({QStringLiteral("文档"), QStringLiteral("大小")});
    fileList_->setRootIsDecorated(false);
    fileList_->setUniformRowHeights(true);
    fileList_->setAlternatingRowColors(true);
    fileList_->setSelectionMode(QAbstractItemView::SingleSelection);
    fileList_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileList_->setFocusPolicy(Qt::StrongFocus);
    fileList_->setMinimumHeight(84);
    fileList_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    fileList_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    fileList_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    fileList_->setColumnWidth(1, 96);
    fileList_->setAccessibleName(QStringLiteral("待合并文档列表"));
    fileList_->setAccessibleDescription(QStringLiteral("列出将按顺序合并的文档及其大小，可选中后移除或调整顺序"));
    fileList_->setToolTip(QStringLiteral("待合并文档列表：选中后可上移、下移或移除"));
    fileLayout->addWidget(fileList_, 1);

    QHBoxLayout* listButtons = new QHBoxLayout();
    listButtons->setContentsMargins(0, 0, 0, 0);
    listButtons->setSpacing(6);
    addFilesButton_ = new QPushButton(QStringLiteral("添加文件…"), fileCard);
    addFilesButton_->setObjectName(QStringLiteral("MergeAddFilesButton"));
    addFilesButton_->setAccessibleName(QStringLiteral("添加文件"));
    addFilesButton_->setToolTip(QStringLiteral("选择一个或多个 Markdown / 文本文件加入列表"));
    addCurrentButton_ = new QPushButton(QStringLiteral("添加当前文档"), fileCard);
    addCurrentButton_->setObjectName(QStringLiteral("MergeAddCurrentButton"));
    addCurrentButton_->setAccessibleName(QStringLiteral("添加当前文档"));
    addCurrentButton_->setToolTip(QStringLiteral("将当前标签页的文档（含未保存内容）加入列表"));
    addCurrentButton_->setEnabled(false);
    moveUpButton_ = new QPushButton(QStringLiteral("上移"), fileCard);
    moveUpButton_->setObjectName(QStringLiteral("MergeMoveUpButton"));
    moveUpButton_->setAccessibleName(QStringLiteral("上移选中文档"));
    moveUpButton_->setToolTip(QStringLiteral("将选中的文档在合并顺序中上移一位"));
    moveDownButton_ = new QPushButton(QStringLiteral("下移"), fileCard);
    moveDownButton_->setObjectName(QStringLiteral("MergeMoveDownButton"));
    moveDownButton_->setAccessibleName(QStringLiteral("下移选中文档"));
    moveDownButton_->setToolTip(QStringLiteral("将选中的文档在合并顺序中下移一位"));
    removeButton_ = new QPushButton(QStringLiteral("移除"), fileCard);
    removeButton_->setObjectName(QStringLiteral("MergeRemoveButton"));
    removeButton_->setAccessibleName(QStringLiteral("移除选中文档"));
    removeButton_->setToolTip(QStringLiteral("从待合并列表中移除选中的文档"));
    listButtons->addWidget(addFilesButton_);
    listButtons->addWidget(addCurrentButton_);
    listButtons->addStretch(1);
    listButtons->addWidget(moveUpButton_);
    listButtons->addWidget(moveDownButton_);
    listButtons->addWidget(removeButton_);
    fileLayout->addLayout(listButtons);
    root->addWidget(fileCard, 1);

    // 选项卡片
    auto* optionsCard = new QFrame(this);
    optionsCard->setObjectName(QStringLiteral("MergeOptionsCard"));
    optionsCard->setProperty("card", true);
    QVBoxLayout* optionsLayout = new QVBoxLayout(optionsCard);
    optionsLayout->setContentsMargins(10, 10, 10, 10);
    optionsLayout->setSpacing(8);

    QHBoxLayout* separatorRow = new QHBoxLayout();
    separatorRow->setContentsMargins(0, 0, 0, 0);
    separatorRow->setSpacing(8);
    auto* optionsTitle = makeLabel(QStringLiteral("合并选项"), "section", optionsCard);
    auto* separatorLabel = makeLabel(QStringLiteral("分隔方式"), "muted", optionsCard);
    separatorCombo_ = new QComboBox(optionsCard);
    separatorCombo_->setObjectName(QStringLiteral("MergeSeparatorCombo"));
    separatorCombo_->addItem(QStringLiteral("空行分隔"), static_cast<int>(MergeSeparator::BlankLine));
    separatorCombo_->addItem(QStringLiteral("分隔线（---）"), static_cast<int>(MergeSeparator::HorizontalRule));
    separatorCombo_->addItem(QStringLiteral("自定义分隔符"), static_cast<int>(MergeSeparator::Custom));
    separatorCombo_->setMinimumWidth(150);
    separatorCombo_->setAccessibleName(QStringLiteral("文档分隔方式"));
    separatorCombo_->setToolTip(QStringLiteral("选择相邻两个文档之间的分隔方式"));
    customSeparatorEdit_ = new QLineEdit(optionsCard);
    customSeparatorEdit_->setObjectName(QStringLiteral("MergeCustomSeparatorEdit"));
    customSeparatorEdit_->setPlaceholderText(QStringLiteral("自定义分隔符，例如 *** 或 <!-- 分节 -->"));
    customSeparatorEdit_->setAccessibleName(QStringLiteral("自定义分隔符"));
    customSeparatorEdit_->setToolTip(QStringLiteral("仅在“自定义分隔符”时生效；前后会自动保留空行"));
    customSeparatorEdit_->setEnabled(false);
    separatorRow->addWidget(optionsTitle);
    separatorRow->addSpacing(8);
    separatorRow->addWidget(separatorLabel);
    separatorRow->addWidget(separatorCombo_);
    separatorRow->addWidget(customSeparatorEdit_, 1);
    optionsLayout->addLayout(separatorRow);

    QHBoxLayout* checkRow = new QHBoxLayout();
    checkRow->setContentsMargins(0, 0, 0, 0);
    checkRow->setSpacing(16);
    sourceHeadingsCheck_ = new QCheckBox(QStringLiteral("为每个文档添加一级标题（# 文件名）"), optionsCard);
    sourceHeadingsCheck_->setObjectName(QStringLiteral("MergeSourceHeadingsCheck"));
    sourceHeadingsCheck_->setAccessibleName(QStringLiteral("为每个文档添加一级标题"));
    sourceHeadingsCheck_->setToolTip(QStringLiteral("在每个文档前插入 # 标题；若文档首行已是同名 H1 则不重复添加"));
    tocCheck_ = new QCheckBox(QStringLiteral("在开头生成目录（H1–H3）"), optionsCard);
    tocCheck_->setObjectName(QStringLiteral("MergeTocCheck"));
    tocCheck_->setAccessibleName(QStringLiteral("生成目录"));
    tocCheck_->setToolTip(QStringLiteral("根据合并后的标题生成 GitHub 风格目录（支持中文锚点）"));
    checkRow->addWidget(sourceHeadingsCheck_);
    checkRow->addWidget(tocCheck_);
    checkRow->addStretch(1);
    optionsLayout->addLayout(checkRow);
    root->addWidget(optionsCard);

    // 输出路径
    QHBoxLayout* outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(2, 0, 2, 0);
    outputRow->setSpacing(8);
    auto* outputLabel = makeLabel(QStringLiteral("输出文件"), "section", this);
    outputPathEdit_ = new QLineEdit(this);
    outputPathEdit_->setObjectName(QStringLiteral("MergeOutputPathEdit"));
    outputPathEdit_->setPlaceholderText(QStringLiteral("选择或输入合并后的 Markdown 文件路径"));
    outputPathEdit_->setAccessibleName(QStringLiteral("输出文件路径"));
    outputPathEdit_->setToolTip(QStringLiteral("合并结果写入该文件（原子写入）；不能与任一源文件相同"));
    outputPathEdit_->setClearButtonEnabled(true);
    browseOutputButton_ = new QPushButton(QStringLiteral("浏览…"), this);
    browseOutputButton_->setObjectName(QStringLiteral("MergeBrowseOutputButton"));
    browseOutputButton_->setAccessibleName(QStringLiteral("浏览输出文件路径"));
    browseOutputButton_->setToolTip(QStringLiteral("选择合并结果的保存位置"));
    outputRow->addWidget(outputLabel);
    outputRow->addWidget(outputPathEdit_, 1);
    outputRow->addWidget(browseOutputButton_);
    root->addLayout(outputRow);

    outputHintLabel_ = makeLabel(QString(), "warning", this);
    outputHintLabel_->setObjectName(QStringLiteral("MergeOutputHintLabel"));
    outputHintLabel_->setWordWrap(true);
    outputHintLabel_->setVisible(false);
    root->addWidget(outputHintLabel_);

    // 错误条与信息行
    errorBanner_ = new QFrame(this);
    errorBanner_->setObjectName(QStringLiteral("MergeErrorBanner"));
    errorBanner_->setProperty("role", QStringLiteral("banner-error"));
    QHBoxLayout* errorLayout = new QHBoxLayout(errorBanner_);
    errorLayout->setContentsMargins(10, 7, 10, 7);
    errorLabel_ = makeLabel(QString(), "error", errorBanner_);
    errorLabel_->setObjectName(QStringLiteral("MergeErrorLabel"));
    errorLabel_->setWordWrap(true);
    errorLabel_->setAccessibleName(QStringLiteral("合并错误提示"));
    errorLayout->addWidget(errorLabel_);
    errorBanner_->setVisible(false);
    root->addWidget(errorBanner_);

    infoLabel_ = makeLabel(QString(), "info", this);
    infoLabel_->setObjectName(QStringLiteral("MergeInfoLabel"));
    infoLabel_->setWordWrap(true);
    infoLabel_->setVisible(false);
    root->addWidget(infoLabel_);

    // 底部按钮
    QHBoxLayout* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 2, 0, 0);
    bottomRow->setSpacing(8);
    bottomRow->addStretch(1);
    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    cancelButton_->setObjectName(QStringLiteral("MergeCancelButton"));
    cancelButton_->setAccessibleName(QStringLiteral("取消合并"));
    cancelButton_->setAutoDefault(false);
    cancelButton_->setDefault(false);
    confirmButton_ = new QPushButton(QStringLiteral("合并"), this);
    confirmButton_->setObjectName(QStringLiteral("MergeConfirmButton"));
    confirmButton_->setAccessibleName(QStringLiteral("开始合并"));
    confirmButton_->setToolTip(QStringLiteral("校验并合并所有文档到输出文件"));
    confirmButton_->setProperty("primary", true);
    confirmButton_->setDefault(true);
    confirmButton_->setAutoDefault(true);
    bottomRow->addWidget(cancelButton_);
    bottomRow->addWidget(confirmButton_);
    root->addLayout(bottomRow);

    // Tab 顺序：列表 → 操作按钮 → 选项 → 输出 → 取消/合并
    setTabOrder(fileList_, addFilesButton_);
    setTabOrder(addFilesButton_, addCurrentButton_);
    setTabOrder(addCurrentButton_, moveUpButton_);
    setTabOrder(moveUpButton_, moveDownButton_);
    setTabOrder(moveDownButton_, removeButton_);
    setTabOrder(removeButton_, separatorCombo_);
    setTabOrder(separatorCombo_, customSeparatorEdit_);
    setTabOrder(customSeparatorEdit_, sourceHeadingsCheck_);
    setTabOrder(sourceHeadingsCheck_, tocCheck_);
    setTabOrder(tocCheck_, outputPathEdit_);
    setTabOrder(outputPathEdit_, browseOutputButton_);
    setTabOrder(browseOutputButton_, cancelButton_);
    setTabOrder(cancelButton_, confirmButton_);

    connect(addFilesButton_, &QPushButton::clicked, this, &MergeDocumentsDialog::onAddFilesClicked);
    connect(addCurrentButton_, &QPushButton::clicked, this, &MergeDocumentsDialog::onAddCurrentClicked);
    connect(removeButton_, &QPushButton::clicked, this, &MergeDocumentsDialog::onRemoveClicked);
    connect(moveUpButton_, &QPushButton::clicked, this, &MergeDocumentsDialog::onMoveUpClicked);
    connect(moveDownButton_, &QPushButton::clicked, this, &MergeDocumentsDialog::onMoveDownClicked);
    connect(browseOutputButton_, &QPushButton::clicked, this, &MergeDocumentsDialog::onBrowseOutputClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(confirmButton_, &QPushButton::clicked, this, [this]() { performMerge(); });
    connect(separatorCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onSeparatorChanged(); });
    connect(sourceHeadingsCheck_, &QCheckBox::toggled, this, [this](bool) { onOptionChanged(); });
    connect(tocCheck_, &QCheckBox::toggled, this, [this](bool) { onOptionChanged(); });
    connect(outputPathEdit_, &QLineEdit::textChanged, this, [this](const QString&) { onOutputTextChanged(); });
    connect(outputPathEdit_, &QLineEdit::textEdited, this, [this](const QString&) { setError(QString()); });
    connect(fileList_, &QTreeWidget::itemSelectionChanged, this, &MergeDocumentsDialog::onSelectionChanged);
    connect(fileList_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int) {
        // 双击不执行危险动作，保持选择即可
    });

    updateButtons();
    updateCountLabel();
    onSeparatorChanged();
}

void MergeDocumentsDialog::applyThemeStyle()
{
    const doctoolstyle::Tokens tokens = doctoolstyle::makeTokens(theme_);
    doctoolstyle::applyPalette(this, tokens);
    setStyleSheet(doctoolstyle::baseStyleSheet(QStringLiteral("MergeDocumentsDialog"), tokens));
}

void MergeDocumentsDialog::onAddFilesClicked()
{
    QString startDir;
    if (!entries_.isEmpty() && !entries_.last().input.path.isEmpty()) {
        startDir = QFileInfo(entries_.last().input.path).absolutePath();
    } else if (!currentPath_.isEmpty()) {
        startDir = QFileInfo(currentPath_).absolutePath();
    } else {
        startDir = QDir::homePath();
    }
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("添加待合并文档"), startDir,
        QStringLiteral("Markdown 文档 (*.md *.markdown *.mdown *.mkd *.txt);;所有文件 (*)"));
    if (files.isEmpty()) {
        return;
    }
    addFiles(files);
}

void MergeDocumentsDialog::onAddCurrentClicked()
{
    addCurrentDocument();
}

void MergeDocumentsDialog::onRemoveClicked()
{
    removeSelected();
}

void MergeDocumentsDialog::onMoveUpClicked()
{
    moveDocumentUp();
}

void MergeDocumentsDialog::onMoveDownClicked()
{
    moveDocumentDown();
}

void MergeDocumentsDialog::onBrowseOutputClicked()
{
    const QString suggested = outputPathEdit_->text().trimmed().isEmpty()
        ? suggestedOutputPath()
        : outputPathEdit_->text().trimmed();
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择合并输出文件"),
        suggested.isEmpty() ? QDir::homePath() + QStringLiteral("/merged.md") : suggested,
        QStringLiteral("Markdown 文档 (*.md);;所有文件 (*)"));
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".md");
    }
    setOutputPath(path);
}

void MergeDocumentsDialog::onSeparatorChanged()
{
    const auto mode = static_cast<MergeSeparator>(separatorCombo_->currentData().toInt());
    const bool custom = mode == MergeSeparator::Custom;
    customSeparatorEdit_->setEnabled(custom);
    customSeparatorEdit_->setPlaceholderText(
        custom ? QStringLiteral("自定义分隔符，例如 *** 或 <!-- 分节 -->")
               : QStringLiteral("选择“自定义分隔符”后输入"));
    setError(QString());
}

void MergeDocumentsDialog::onOptionChanged()
{
    setError(QString());
}

void MergeDocumentsDialog::onOutputTextChanged()
{
    refreshOutputHint();
}

void MergeDocumentsDialog::onSelectionChanged()
{
    updateButtons();
}

void MergeDocumentsDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    refreshOutputHint();
    if (fileList_) {
        fileList_->setFocus(Qt::OtherFocusReason);
    }
}

QString MergeDocumentsDialog::displayNameFor(const Entry& entry) const
{
    if (entry.isCurrent) {
        QString name = entry.input.title.trimmed();
        if (name.isEmpty() && !entry.input.path.isEmpty()) {
            name = QFileInfo(entry.input.path).fileName();
        }
        if (name.isEmpty()) {
            name = QStringLiteral("未命名");
        }
        return name + QStringLiteral("（当前标签页）");
    }
    if (!entry.input.path.isEmpty()) {
        return QFileInfo(entry.input.path).fileName();
    }
    if (!entry.input.title.trimmed().isEmpty()) {
        return entry.input.title.trimmed();
    }
    return QStringLiteral("未命名文档");
}

bool MergeDocumentsDialog::selectExistingPath(const QString& path, int* rowOut) const
{
    if (path.trimmed().isEmpty()) {
        return false;
    }
    for (int i = 0; i < entries_.size(); ++i) {
        const Entry& e = entries_.at(i);
        if (e.isCurrent) {
            continue;
        }
        if (!e.input.path.isEmpty() && pathsReferToSameFile(e.input.path, path)) {
            if (rowOut) {
                *rowOut = i;
            }
            return true;
        }
    }
    return false;
}

bool MergeDocumentsDialog::currentAlreadyAdded() const
{
    for (const Entry& e : entries_) {
        if (e.isCurrent) {
            return true;
        }
        if (!currentPath_.trimmed().isEmpty() && !e.input.path.isEmpty()
            && pathsReferToSameFile(e.input.path, currentPath_)) {
            return true;
        }
    }
    return false;
}

QString MergeDocumentsDialog::suggestedOutputPath() const
{
    QString sourcePath;
    if (!entries_.isEmpty()) {
        sourcePath = entries_.first().input.path;
    }
    if (sourcePath.isEmpty()) {
        sourcePath = currentPath_;
    }
    if (sourcePath.trimmed().isEmpty()) {
        return QString();
    }
    const QFileInfo fi(sourcePath);
    return fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral("-merged.md");
}

void MergeDocumentsDialog::refreshList(int selectRow)
{
    if (!fileList_) {
        return;
    }
    {
        QSignalBlocker blocker(fileList_);
        fileList_->clear();
        for (const Entry& e : entries_) {
            auto* item = new QTreeWidgetItem(fileList_);
            item->setText(0, displayNameFor(e));
            item->setText(1, formatListSize(e.displaySize));
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            const QString tip = e.isCurrent
                ? QStringLiteral("当前标签页内容（含未保存修改）")
                : e.input.path;
            item->setToolTip(0, tip);
            item->setToolTip(1, tip);
        }
        if (selectRow >= 0 && selectRow < entries_.size()) {
            fileList_->setCurrentItem(fileList_->topLevelItem(selectRow));
        }
    }
    updateButtons();
    updateCountLabel();
    refreshOutputHint();
}

void MergeDocumentsDialog::updateButtons()
{
    const int row = selectedRow();
    const bool hasSelection = row >= 0;
    removeButton_->setEnabled(hasSelection);
    moveUpButton_->setEnabled(hasSelection && row > 0);
    moveDownButton_->setEnabled(hasSelection && row < entries_.size() - 1);
    const bool canAddCurrent = currentDocAvailable_ && !currentAlreadyAdded();
    addCurrentButton_->setEnabled(canAddCurrent);
    if (!currentDocAvailable_) {
        addCurrentButton_->setToolTip(QStringLiteral("当前没有打开的文档"));
    } else if (!canAddCurrent) {
        addCurrentButton_->setToolTip(QStringLiteral("当前文档已在待合并列表中"));
    } else {
        addCurrentButton_->setToolTip(QStringLiteral("将当前标签页的文档（含未保存内容）加入列表"));
    }
}

void MergeDocumentsDialog::updateCountLabel()
{
    if (!countLabel_) {
        return;
    }
    if (entries_.isEmpty()) {
        countLabel_->setText(QStringLiteral("尚未添加文档"));
        return;
    }
    qint64 total = 0;
    for (const Entry& e : entries_) {
        total += e.displaySize;
    }
    countLabel_->setText(QStringLiteral("共 %1 个文档 · 合计 %2")
                             .arg(entries_.size())
                             .arg(formatListSize(total)));
}

void MergeDocumentsDialog::refreshOutputHint()
{
    if (!outputHintLabel_) {
        return;
    }
    const QString path = outputPathEdit_->text().trimmed();
    if (path.isEmpty()) {
        outputHintLabel_->clear();
        outputHintLabel_->setVisible(false);
        return;
    }
    const QFileInfo fi(path);
    QString hint;
    if (fi.exists() && fi.isDir()) {
        hint = QStringLiteral("输出路径是一个目录，请输入文件路径。");
    } else {
        bool sameAsInput = false;
        for (const Entry& e : entries_) {
            if (!e.input.path.isEmpty() && pathsReferToSameFile(path, e.input.path)) {
                sameAsInput = true;
                break;
            }
        }
        if (sameAsInput) {
            hint = QStringLiteral("输出路径不能与待合并的源文件相同，请更换输出文件名。");
        } else if (fi.exists()) {
            hint = QStringLiteral("输出文件已存在，合并时将覆盖该文件。");
        }
    }
    outputHintLabel_->setText(hint);
    outputHintLabel_->setVisible(!hint.isEmpty());
}

void MergeDocumentsDialog::setError(const QString& message)
{
    if (!errorLabel_ || !errorBanner_) {
        return;
    }
    errorLabel_->setText(message);
    errorBanner_->setVisible(!message.isEmpty());
}

void MergeDocumentsDialog::setInfo(const QString& message)
{
    if (!infoLabel_) {
        return;
    }
    infoLabel_->setText(message);
    infoLabel_->setVisible(!message.isEmpty());
}

QString MergeDocumentsDialog::errorText() const
{
    return errorLabel_ ? errorLabel_->text() : QString();
}

bool MergeDocumentsDialog::addFile(const QString& path, QString* error)
{
    const QFileInfo fi(path);
    if (!fi.exists()) {
        if (error) {
            *error = QStringLiteral("文件不存在：%1").arg(path);
        }
        return false;
    }
    if (fi.isDir()) {
        if (error) {
            *error = QStringLiteral("不是文件：%1").arg(path);
        }
        return false;
    }
    int existingRow = -1;
    if (selectExistingPath(fi.absoluteFilePath(), &existingRow)) {
        refreshList(existingRow);
        setInfo(QStringLiteral("该文件已在待合并列表中：%1").arg(fi.fileName()));
        setError(QString());
        return true;
    }
    const LoadResult loaded = loadTextFile(fi.absoluteFilePath());
    if (!loaded.ok) {
        if (error) {
            *error = QStringLiteral("无法读取「%1」：%2").arg(fi.fileName(), loaded.error);
        }
        return false;
    }
    if (loaded.binary) {
        if (error) {
            *error = QStringLiteral("「%1」包含二进制内容，无法合并").arg(fi.fileName());
        }
        return false;
    }
    Entry e;
    e.input.path = fi.absoluteFilePath();
    e.input.title = fi.completeBaseName();
    e.input.content = loaded.data.text;
    e.isCurrent = false;
    e.displaySize = fi.size();
    entries_.append(e);
    if (outputPathEdit_->text().trimmed().isEmpty()) {
        const QString suggested = suggestedOutputPath();
        if (!suggested.isEmpty()) {
            QSignalBlocker blocker(outputPathEdit_);
            outputPathEdit_->setText(suggested);
        }
    }
    setError(QString());
    setInfo(QString());
    refreshList(entries_.size() - 1);
    return true;
}

void MergeDocumentsDialog::addFiles(const QStringList& paths, QStringList* errors)
{
    QStringList collected;
    for (const QString& path : paths) {
        QString err;
        if (!addFile(path, &err) && !err.isEmpty()) {
            collected.append(err);
        }
    }
    if (!collected.isEmpty()) {
        setError(collected.first());
    }
    if (errors) {
        errors->append(collected);
    }
}

void MergeDocumentsDialog::addDocument(const MergeDocumentInput& input)
{
    Entry e;
    e.input = input;
    e.isCurrent = false;
    e.fromMemory = true;
    e.displaySize = input.content.toUtf8().size();
    entries_.append(e);
    if (outputPathEdit_->text().trimmed().isEmpty()) {
        const QString suggested = suggestedOutputPath();
        if (!suggested.isEmpty()) {
            QSignalBlocker blocker(outputPathEdit_);
            outputPathEdit_->setText(suggested);
        }
    }
    setError(QString());
    refreshList(entries_.size() - 1);
}

void MergeDocumentsDialog::setCurrentDocument(const QString& path, const QString& title,
                                              const QString& content)
{
    currentPath_ = path;
    currentTitle_ = title;
    currentContent_ = content;
    currentDocAvailable_ = true;
    updateButtons();
}

bool MergeDocumentsDialog::addCurrentDocument()
{
    if (!currentDocAvailable_) {
        setError(QStringLiteral("当前没有打开的文档"));
        return false;
    }
    for (int i = 0; i < entries_.size(); ++i) {
        const Entry& e = entries_.at(i);
        if (e.isCurrent
            || (!currentPath_.trimmed().isEmpty() && !e.input.path.isEmpty()
                && pathsReferToSameFile(e.input.path, currentPath_))) {
            refreshList(i);
            setInfo(QStringLiteral("当前文档已在待合并列表中。"));
            setError(QString());
            return true;
        }
    }
    Entry e;
    e.input.path = currentPath_;
    e.input.title = currentTitle_.trimmed().isEmpty()
        ? QFileInfo(currentPath_).completeBaseName()
        : currentTitle_.trimmed();
    e.input.content = currentContent_;
    e.isCurrent = true;
    e.fromMemory = true;
    e.displaySize = currentContent_.toUtf8().size();
    entries_.append(e);
    if (outputPathEdit_->text().trimmed().isEmpty()) {
        const QString suggested = suggestedOutputPath();
        if (!suggested.isEmpty()) {
            QSignalBlocker blocker(outputPathEdit_);
            outputPathEdit_->setText(suggested);
        }
    }
    setError(QString());
    setInfo(QString());
    refreshList(entries_.size() - 1);
    return true;
}

QStringList MergeDocumentsDialog::documentPaths() const
{
    QStringList paths;
    paths.reserve(entries_.size());
    for (const Entry& e : entries_) {
        paths.append(e.input.path);
    }
    return paths;
}

bool MergeDocumentsDialog::selectDocumentRow(int row)
{
    if (!fileList_ || row < 0 || row >= entries_.size()) {
        return false;
    }
    fileList_->setCurrentItem(fileList_->topLevelItem(row));
    return true;
}

int MergeDocumentsDialog::selectedRow() const
{
    if (!fileList_ || !fileList_->currentItem()) {
        return -1;
    }
    return fileList_->indexOfTopLevelItem(fileList_->currentItem());
}

void MergeDocumentsDialog::moveDocumentUp()
{
    const int row = selectedRow();
    if (row <= 0 || row >= entries_.size()) {
        return;
    }
    entries_.swapItemsAt(row, row - 1);
    refreshList(row - 1);
    setError(QString());
}

void MergeDocumentsDialog::moveDocumentDown()
{
    const int row = selectedRow();
    if (row < 0 || row + 1 >= entries_.size()) {
        return;
    }
    entries_.swapItemsAt(row, row + 1);
    refreshList(row + 1);
    setError(QString());
}

void MergeDocumentsDialog::removeSelected()
{
    const int row = selectedRow();
    if (row < 0 || row >= entries_.size()) {
        return;
    }
    entries_.removeAt(row);
    refreshList(qMin(row, entries_.size() - 1));
    setError(QString());
    setInfo(QString());
}

void MergeDocumentsDialog::setOutputPath(const QString& path)
{
    if (!outputPathEdit_) {
        return;
    }
    outputPathEdit_->setText(path);
    refreshOutputHint();
    setError(QString());
}

QString MergeDocumentsDialog::outputPath() const
{
    return outputPathEdit_ ? outputPathEdit_->text().trimmed() : QString();
}

void MergeDocumentsDialog::setOptions(const MergeOptions& options)
{
    const int data = static_cast<int>(options.separator);
    const int idx = separatorCombo_->findData(data);
    separatorCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
    customSeparatorEdit_->setText(options.customSeparator);
    sourceHeadingsCheck_->setChecked(options.addSourceHeadings);
    tocCheck_->setChecked(options.generateToc);
    onSeparatorChanged();
}

MergeOptions MergeDocumentsDialog::options() const
{
    MergeOptions o;
    o.separator = static_cast<MergeSeparator>(separatorCombo_->currentData().toInt());
    o.customSeparator = customSeparatorEdit_->text();
    o.addSourceHeadings = sourceHeadingsCheck_->isChecked();
    o.generateToc = tocCheck_->isChecked();
    return o;
}

void MergeDocumentsDialog::setSeparatorMode(MergeSeparator mode)
{
    const int idx = separatorCombo_->findData(static_cast<int>(mode));
    if (idx >= 0) {
        separatorCombo_->setCurrentIndex(idx);
    }
}

void MergeDocumentsDialog::setCustomSeparator(const QString& separator)
{
    customSeparatorEdit_->setText(separator);
}

void MergeDocumentsDialog::setAddSourceHeadings(bool enabled)
{
    sourceHeadingsCheck_->setChecked(enabled);
}

void MergeDocumentsDialog::setGenerateToc(bool enabled)
{
    tocCheck_->setChecked(enabled);
}

bool MergeDocumentsDialog::performMerge()
{
    lastWarnings_.clear();
    if (entries_.isEmpty()) {
        setError(QStringLiteral("请至少添加一个待合并的文档"));
        return false;
    }
    const QString outText = outputPathEdit_->text().trimmed();
    if (outText.isEmpty()) {
        setError(QStringLiteral("请选择输出文件路径"));
        return false;
    }
    const QFileInfo outInfo(outText);
    const QString outAbs = outInfo.absoluteFilePath();
    for (const Entry& e : entries_) {
        if (!e.input.path.isEmpty() && pathsReferToSameFile(outAbs, e.input.path)) {
            setError(QStringLiteral("输出文件不能与输入的源文件相同：%1").arg(displayNameFor(e)));
            return false;
        }
    }
    if (outInfo.exists() && outInfo.isDir()) {
        setError(QStringLiteral("输出路径是一个目录，请输入文件路径"));
        return false;
    }
    const QString outDir = outInfo.absolutePath();
    const QFileInfo dirInfo(outDir);
    if (!dirInfo.exists() || !dirInfo.isDir()) {
        setError(QStringLiteral("输出目录不存在：%1").arg(outDir));
        return false;
    }
    if (!dirInfo.isWritable()) {
        setError(QStringLiteral("输出目录不可写：%1").arg(outDir));
        return false;
    }

    QVector<MergeDocumentInput> inputs;
    inputs.reserve(entries_.size());
    for (const Entry& e : entries_) {
        if (e.fromMemory) {
            inputs.append(e.input);
            continue;
        }
        const QFileInfo fi(e.input.path);
        if (!fi.exists() || !fi.isFile()) {
            setError(QStringLiteral("文件不存在：%1").arg(e.input.path));
            return false;
        }
        const LoadResult loaded = loadTextFile(fi.absoluteFilePath());
        if (!loaded.ok) {
            setError(QStringLiteral("无法读取「%1」：%2").arg(fi.fileName(), loaded.error));
            return false;
        }
        if (loaded.binary) {
            setError(QStringLiteral("「%1」包含二进制内容，无法合并").arg(fi.fileName()));
            return false;
        }
        MergeDocumentInput in;
        in.path = fi.absoluteFilePath();
        in.title = fi.completeBaseName();
        in.content = loaded.data.text;
        inputs.append(in);
    }

    const MergeOptions opts = options();
    if (opts.separator == MergeSeparator::Custom && opts.customSeparator.trimmed().isEmpty()) {
        setError(QStringLiteral("自定义分隔符不能为空"));
        return false;
    }
    const MergeResult merged = mergeMarkdownDocuments(inputs, opts);
    if (!merged.ok) {
        setError(merged.error.isEmpty() ? QStringLiteral("合并失败") : merged.error);
        return false;
    }
    QString writeError;
    if (!writeTextFileAtomic(outAbs, merged.content, &writeError)) {
        setError(writeError.isEmpty() ? QStringLiteral("写入输出文件失败") : writeError);
        return false;
    }
    mergedFilePath_ = QFileInfo(outAbs).absoluteFilePath();
    lastWarnings_ = merged.warnings;
    setError(QString());
    accept();
    return true;
}

} // namespace qingmo
