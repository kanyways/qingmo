// QingMo - 拆分 Markdown 文档对话框实现
#include "ui/splitdocumentdialog.h"

#include "ui/doctoolstyle.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace qingmo {

namespace {

constexpr int kMaxPreviewRows = 500;
constexpr int kPreviewDebounceMs = 120;

QString formatSplitSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
    }
    return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
}

int countDisplayLines(const QString& text)
{
    QString t = text;
    if (t.startsWith(QChar(0xFEFF))) {
        t.remove(0, 1);
    }
    if (t.isEmpty()) {
        return 0;
    }
    int lines = 1;
    for (QChar c : t) {
        if (c == QLatin1Char('\n')) {
            ++lines;
        }
    }
    if (t.endsWith(QLatin1Char('\n'))) {
        --lines;
    }
    return qMax(1, lines);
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

SplitDocumentDialog::SplitDocumentDialog(const QString& documentPath, const QString& documentTitle,
                                         const QString& content, const Theme& theme, QWidget* parent)
    : QDialog(parent)
    , documentPath_(documentPath)
    , documentTitle_(documentTitle)
    , content_(content)
    , theme_(theme)
{
    setObjectName(QStringLiteral("SplitDocumentDialog"));
    setWindowTitle(QStringLiteral("拆分 Markdown 文档"));
    setModal(true);
    setMinimumSize(680, 480);
    resize(820, 620);

    if (documentTitle_.trimmed().isEmpty()) {
        documentTitle_ = documentPath_.isEmpty() ? QStringLiteral("未命名")
                                                 : QFileInfo(documentPath_).fileName();
    }
    buildUi();
    applyThemeStyle();
    updateControlStates();
    refreshPreview();
}

SplitDocumentDialog::~SplitDocumentDialog() = default;

void SplitDocumentDialog::setTheme(const Theme& theme)
{
    theme_ = theme;
    applyThemeStyle();
}

void SplitDocumentDialog::buildUi()
{
    setAccessibleName(QStringLiteral("拆分 Markdown 文档"));
    setAccessibleDescription(QStringLiteral("按标题级别、行数或大小将当前 Markdown 文档拆分为多个文件"));

    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    // 标题区
    QVBoxLayout* headerLayout = new QVBoxLayout();
    headerLayout->setContentsMargins(2, 0, 2, 0);
    headerLayout->setSpacing(2);
    auto* titleLabel = makeLabel(QStringLiteral("拆分 Markdown 文档"), "title", this);
    titleLabel->setObjectName(QStringLiteral("SplitTitleLabel"));
    const qint64 contentBytes = content_.toUtf8().size();
    const int lineCount = countDisplayLines(content_);
    docInfoLabel_ = makeLabel(QStringLiteral("文档：%1 · %2 · %3 行")
                                  .arg(documentTitle_, formatSplitSize(contentBytes))
                                  .arg(lineCount),
                              "muted", this);
    docInfoLabel_->setObjectName(QStringLiteral("SplitDocInfoLabel"));
    docInfoLabel_->setWordWrap(true);
    headerLayout->addWidget(titleLabel);
    headerLayout->addWidget(docInfoLabel_);
    root->addLayout(headerLayout);

    // 选项卡片
    auto* optionsCard = new QFrame(this);
    optionsCard->setObjectName(QStringLiteral("SplitOptionsCard"));
    optionsCard->setProperty("card", true);
    QVBoxLayout* optionsLayout = new QVBoxLayout(optionsCard);
    optionsLayout->setContentsMargins(12, 10, 12, 10);
    optionsLayout->setSpacing(8);

    // 第一行：拆分方式
    QHBoxLayout* modeRow = new QHBoxLayout();
    modeRow->setContentsMargins(0, 0, 0, 0);
    modeRow->setSpacing(8);
    auto* modeTitle = makeLabel(QStringLiteral("拆分方式"), "section", optionsCard);
    headingRadio_ = new QRadioButton(QStringLiteral("按标题级别"), optionsCard);
    headingRadio_->setObjectName(QStringLiteral("SplitModeHeadingRadio"));
    headingRadio_->setAccessibleName(QStringLiteral("按标题级别拆分"));
    headingRadio_->setToolTip(QStringLiteral("在每个指定级别的 ATX 标题前切分（忽略代码块与注释中的伪标题）"));
    headingRadio_->setChecked(true);
    headingLevelCombo_ = new QComboBox(optionsCard);
    headingLevelCombo_->setObjectName(QStringLiteral("SplitHeadingLevelCombo"));
    for (int level = 1; level <= 6; ++level) {
        headingLevelCombo_->addItem(QStringLiteral("H%1 级").arg(level), level);
    }
    headingLevelCombo_->setCurrentIndex(1); // H2
    headingLevelCombo_->setMinimumWidth(96);
    headingLevelCombo_->setAccessibleName(QStringLiteral("标题级别"));
    headingLevelCombo_->setToolTip(QStringLiteral("选择用于切分的标题级别（H1–H6）"));
    linesRadio_ = new QRadioButton(QStringLiteral("按行数"), optionsCard);
    linesRadio_->setObjectName(QStringLiteral("SplitModeLinesRadio"));
    linesRadio_->setAccessibleName(QStringLiteral("按行数拆分"));
    linesRadio_->setToolTip(QStringLiteral("按行边界切分，尽量不切断围栏代码块"));
    linesSpin_ = new QSpinBox(optionsCard);
    linesSpin_->setObjectName(QStringLiteral("SplitLinesSpin"));
    linesSpin_->setRange(1, 100000);
    linesSpin_->setValue(500);
    linesSpin_->setSuffix(QStringLiteral(" 行"));
    linesSpin_->setKeyboardTracking(false);
    linesSpin_->setMinimumWidth(92);
    linesSpin_->setAccessibleName(QStringLiteral("每个文件的行数"));
    linesSpin_->setToolTip(QStringLiteral("每个分段的目标行数（1–100000）"));
    bytesRadio_ = new QRadioButton(QStringLiteral("按大小"), optionsCard);
    bytesRadio_->setObjectName(QStringLiteral("SplitModeBytesRadio"));
    bytesRadio_->setAccessibleName(QStringLiteral("按大小拆分"));
    bytesRadio_->setToolTip(QStringLiteral("按 UTF-8 字节上限在行边界切分，不截断多字节字符"));
    maxBytesSpin_ = new QSpinBox(optionsCard);
    maxBytesSpin_->setObjectName(QStringLiteral("SplitMaxBytesSpin"));
    maxBytesSpin_->setRange(1, 65536);
    maxBytesSpin_->setValue(256);
    maxBytesSpin_->setSuffix(QStringLiteral(" KB"));
    maxBytesSpin_->setKeyboardTracking(false);
    maxBytesSpin_->setMinimumWidth(102);
    maxBytesSpin_->setAccessibleName(QStringLiteral("每个文件的最大大小（KB）"));
    maxBytesSpin_->setToolTip(QStringLiteral("每个分段的目标大小上限（单位 KB，最小 1 KB）"));
    modeRow->addWidget(modeTitle);
    modeRow->addSpacing(4);
    modeRow->addWidget(headingRadio_);
    modeRow->addWidget(headingLevelCombo_);
    modeRow->addSpacing(6);
    modeRow->addWidget(linesRadio_);
    modeRow->addWidget(linesSpin_);
    modeRow->addSpacing(6);
    modeRow->addWidget(bytesRadio_);
    modeRow->addWidget(maxBytesSpin_);
    modeRow->addStretch(1);
    optionsLayout->addLayout(modeRow);

    // 第二行：输出目录与前缀
    QHBoxLayout* outputRow = new QHBoxLayout();
    outputRow->setContentsMargins(0, 0, 0, 0);
    outputRow->setSpacing(8);
    auto* outputTitle = makeLabel(QStringLiteral("输出"), "section", optionsCard);
    auto* dirLabel = makeLabel(QStringLiteral("目录"), "muted", optionsCard);
    outputDirEdit_ = new QLineEdit(optionsCard);
    outputDirEdit_->setObjectName(QStringLiteral("SplitOutputDirEdit"));
    outputDirEdit_->setAccessibleName(QStringLiteral("拆分输出目录"));
    outputDirEdit_->setToolTip(QStringLiteral("拆分文件写入的目录；不存在时将在拆分时自动创建"));
    if (!documentPath_.trimmed().isEmpty()) {
        outputDirEdit_->setText(QFileInfo(documentPath_).absolutePath());
    } else {
        outputDirEdit_->setText(QDir::homePath());
    }
    browseDirButton_ = new QPushButton(QStringLiteral("浏览…"), optionsCard);
    browseDirButton_->setObjectName(QStringLiteral("SplitBrowseDirButton"));
    browseDirButton_->setAccessibleName(QStringLiteral("浏览输出目录"));
    browseDirButton_->setToolTip(QStringLiteral("选择拆分结果的输出目录"));
    auto* prefixLabel = makeLabel(QStringLiteral("前缀"), "muted", optionsCard);
    prefixEdit_ = new QLineEdit(optionsCard);
    prefixEdit_->setObjectName(QStringLiteral("SplitPrefixEdit"));
    prefixEdit_->setAccessibleName(QStringLiteral("文件名前缀"));
    prefixEdit_->setToolTip(QStringLiteral("拆分文件名前缀；留空时使用 part"));
    prefixEdit_->setPlaceholderText(QStringLiteral("默认使用文档名"));
    prefixEdit_->setMinimumWidth(120);
    prefixEdit_->setMaximumWidth(190);
    QString defaultPrefix;
    if (!documentPath_.trimmed().isEmpty()) {
        defaultPrefix = QFileInfo(documentPath_).completeBaseName();
    }
    if (defaultPrefix.trimmed().isEmpty()) {
        defaultPrefix = QStringLiteral("part");
    }
    prefixEdit_->setText(defaultPrefix);
    outputRow->addWidget(outputTitle);
    outputRow->addSpacing(4);
    outputRow->addWidget(dirLabel);
    outputRow->addWidget(outputDirEdit_, 1);
    outputRow->addWidget(browseDirButton_);
    outputRow->addSpacing(6);
    outputRow->addWidget(prefixLabel);
    outputRow->addWidget(prefixEdit_);
    optionsLayout->addLayout(outputRow);

    // 第三行：复选选项
    QHBoxLayout* checkRow = new QHBoxLayout();
    checkRow->setContentsMargins(0, 0, 0, 0);
    checkRow->setSpacing(12);
    preambleCheck_ = new QCheckBox(QStringLiteral("前言单独成段"), optionsCard);
    preambleCheck_->setObjectName(QStringLiteral("SplitPreambleCheck"));
    preambleCheck_->setAccessibleName(QStringLiteral("首个标题前的内容单独作为前言"));
    preambleCheck_->setToolTip(QStringLiteral("按标题拆分时，首个匹配标题前的有效内容单独生成 00-前言 分段"));
    preambleCheck_->setChecked(true);
    headingFilenameCheck_ = new QCheckBox(QStringLiteral("标题作为文件名"), optionsCard);
    headingFilenameCheck_->setObjectName(QStringLiteral("SplitHeadingFilenameCheck"));
    headingFilenameCheck_->setAccessibleName(QStringLiteral("使用标题生成文件名"));
    headingFilenameCheck_->setToolTip(QStringLiteral("在文件名编号后追加清理后的标题（中文保留）"));
    headingFilenameCheck_->setChecked(true);
    headingKeepCheck_ = new QCheckBox(QStringLiteral("标题保留在分段内"), optionsCard);
    headingKeepCheck_->setObjectName(QStringLiteral("SplitHeadingKeepCheck"));
    headingKeepCheck_->setAccessibleName(QStringLiteral("标题保留在分段内容内"));
    headingKeepCheck_->setToolTip(QStringLiteral("按标题拆分时保留标题行；取消勾选则从分段正文中移除标题行"));
    headingKeepCheck_->setChecked(true);
    autoRenameCheck_ = new QCheckBox(QStringLiteral("同名自动重命名"), optionsCard);
    autoRenameCheck_->setObjectName(QStringLiteral("SplitAutoRenameCheck"));
    autoRenameCheck_->setAccessibleName(QStringLiteral("同名文件自动重命名"));
    autoRenameCheck_->setToolTip(QStringLiteral("输出目录已有同名文件时自动追加 -2/-3 后缀，不覆盖原文件"));
    autoRenameCheck_->setChecked(false);
    checkRow->addWidget(preambleCheck_);
    checkRow->addWidget(headingFilenameCheck_);
    checkRow->addWidget(headingKeepCheck_);
    checkRow->addWidget(autoRenameCheck_);
    checkRow->addStretch(1);
    optionsLayout->addLayout(checkRow);
    root->addWidget(optionsCard);

    // 预览标题行
    QHBoxLayout* previewHeader = new QHBoxLayout();
    previewHeader->setContentsMargins(2, 0, 2, 0);
    previewHeader->setSpacing(8);
    auto* previewTitle = makeLabel(QStringLiteral("拆分预览"), "section", this);
    auto* previewHint = makeLabel(QStringLiteral("修改选项后自动刷新"), "muted", this);
    previewHeader->addWidget(previewTitle);
    previewHeader->addStretch(1);
    previewHeader->addWidget(previewHint);
    root->addLayout(previewHeader);

    previewTable_ = new QTableWidget(this);
    previewTable_->setObjectName(QStringLiteral("SplitPreviewTable"));
    previewTable_->setColumnCount(6);
    previewTable_->setHorizontalHeaderLabels({QStringLiteral("编号"), QStringLiteral("文件名"),
                                              QStringLiteral("行范围"), QStringLiteral("大小"),
                                              QStringLiteral("首行摘要"), QStringLiteral("状态")});
    previewTable_->verticalHeader()->setVisible(false);
    previewTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    previewTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    previewTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    previewTable_->setAlternatingRowColors(true);
    previewTable_->setShowGrid(false);
    previewTable_->setWordWrap(false);
    previewTable_->setFocusPolicy(Qt::StrongFocus);
    previewTable_->setMinimumHeight(130);
    previewTable_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    previewTable_->setAccessibleName(QStringLiteral("拆分预览表格"));
    previewTable_->setAccessibleDescription(QStringLiteral("列出每个分段文件的编号、文件名、行范围、大小、首行摘要与状态"));
    previewTable_->setToolTip(QStringLiteral("拆分预览：确认文件名、行范围与覆盖状态后再执行拆分"));
    QHeaderView* header = previewTable_->horizontalHeader();
    header->setSectionResizeMode(0, QHeaderView::Fixed);
    previewTable_->setColumnWidth(0, 46);
    header->setSectionResizeMode(1, QHeaderView::Interactive);
    previewTable_->setColumnWidth(1, 182);
    header->setSectionResizeMode(2, QHeaderView::Fixed);
    previewTable_->setColumnWidth(2, 78);
    header->setSectionResizeMode(3, QHeaderView::Fixed);
    previewTable_->setColumnWidth(3, 70);
    header->setSectionResizeMode(4, QHeaderView::Stretch);
    header->setSectionResizeMode(5, QHeaderView::Fixed);
    previewTable_->setColumnWidth(5, 88);
    previewTable_->verticalHeader()->setDefaultSectionSize(28);
    root->addWidget(previewTable_, 1);

    summaryLabel_ = makeLabel(QString(), "muted", this);
    summaryLabel_->setObjectName(QStringLiteral("SplitSummaryLabel"));
    summaryLabel_->setWordWrap(true);
    root->addWidget(summaryLabel_);

    errorBanner_ = new QFrame(this);
    errorBanner_->setObjectName(QStringLiteral("SplitErrorBanner"));
    errorBanner_->setProperty("role", QStringLiteral("banner-error"));
    QHBoxLayout* errorLayout = new QHBoxLayout(errorBanner_);
    errorLayout->setContentsMargins(10, 7, 10, 7);
    errorLabel_ = makeLabel(QString(), "error", errorBanner_);
    errorLabel_->setObjectName(QStringLiteral("SplitErrorLabel"));
    errorLabel_->setWordWrap(true);
    errorLabel_->setAccessibleName(QStringLiteral("拆分错误提示"));
    errorLayout->addWidget(errorLabel_);
    errorBanner_->setVisible(false);
    root->addWidget(errorBanner_);

    infoLabel_ = makeLabel(QString(), "warning", this);
    infoLabel_->setObjectName(QStringLiteral("SplitInfoLabel"));
    infoLabel_->setWordWrap(true);
    infoLabel_->setVisible(false);
    root->addWidget(infoLabel_);

    // 底部按钮
    QHBoxLayout* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 2, 0, 0);
    bottomRow->setSpacing(8);
    previewButton_ = new QPushButton(QStringLiteral("预览拆分"), this);
    previewButton_->setObjectName(QStringLiteral("SplitPreviewButton"));
    previewButton_->setAccessibleName(QStringLiteral("刷新拆分预览"));
    previewButton_->setToolTip(QStringLiteral("立即按当前选项重新计算拆分预览"));
    previewButton_->setAutoDefault(false);
    previewButton_->setDefault(false);
    bottomRow->addWidget(previewButton_);
    bottomRow->addStretch(1);
    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    cancelButton_->setObjectName(QStringLiteral("SplitCancelButton"));
    cancelButton_->setAccessibleName(QStringLiteral("取消拆分"));
    cancelButton_->setAutoDefault(false);
    cancelButton_->setDefault(false);
    confirmButton_ = new QPushButton(QStringLiteral("拆分"), this);
    confirmButton_->setObjectName(QStringLiteral("SplitConfirmButton"));
    confirmButton_->setAccessibleName(QStringLiteral("开始拆分并写入文件"));
    confirmButton_->setToolTip(QStringLiteral("按当前拆分计划逐文件原子写入输出目录"));
    confirmButton_->setProperty("primary", true);
    confirmButton_->setDefault(true);
    confirmButton_->setAutoDefault(true);
    bottomRow->addWidget(cancelButton_);
    bottomRow->addWidget(confirmButton_);
    root->addLayout(bottomRow);

    previewTimer_ = new QTimer(this);
    previewTimer_->setSingleShot(true);
    previewTimer_->setInterval(kPreviewDebounceMs);
    connect(previewTimer_, &QTimer::timeout, this, &SplitDocumentDialog::onPreviewTimerTimeout);

    setTabOrder(headingRadio_, headingLevelCombo_);
    setTabOrder(headingLevelCombo_, linesRadio_);
    setTabOrder(linesRadio_, linesSpin_);
    setTabOrder(linesSpin_, bytesRadio_);
    setTabOrder(bytesRadio_, maxBytesSpin_);
    setTabOrder(maxBytesSpin_, outputDirEdit_);
    setTabOrder(outputDirEdit_, browseDirButton_);
    setTabOrder(browseDirButton_, prefixEdit_);
    setTabOrder(prefixEdit_, preambleCheck_);
    setTabOrder(preambleCheck_, headingFilenameCheck_);
    setTabOrder(headingFilenameCheck_, headingKeepCheck_);
    setTabOrder(headingKeepCheck_, autoRenameCheck_);
    setTabOrder(autoRenameCheck_, previewTable_);
    setTabOrder(previewTable_, previewButton_);
    setTabOrder(previewButton_, cancelButton_);
    setTabOrder(cancelButton_, confirmButton_);

    connect(headingRadio_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            onModeChanged();
        }
    });
    connect(linesRadio_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            onModeChanged();
        }
    });
    connect(bytesRadio_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            onModeChanged();
        }
    });
    connect(headingLevelCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onOptionChanged(); });
    connect(linesSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { onOptionChanged(); });
    connect(maxBytesSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { onOptionChanged(); });
    connect(prefixEdit_, &QLineEdit::textChanged, this, [this](const QString&) { onOptionChanged(); });
    connect(outputDirEdit_, &QLineEdit::textEdited, this, [this](const QString&) { onOutputDirEdited(); });
    connect(preambleCheck_, &QCheckBox::toggled, this, [this](bool) { onOptionChanged(); });
    connect(headingFilenameCheck_, &QCheckBox::toggled, this, [this](bool) { onOptionChanged(); });
    connect(headingKeepCheck_, &QCheckBox::toggled, this, [this](bool) { onOptionChanged(); });
    connect(autoRenameCheck_, &QCheckBox::toggled, this, [this](bool) { onOptionChanged(); });
    connect(browseDirButton_, &QPushButton::clicked, this, &SplitDocumentDialog::onBrowseDirClicked);
    connect(previewButton_, &QPushButton::clicked, this, &SplitDocumentDialog::onPreviewClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(confirmButton_, &QPushButton::clicked, this, &SplitDocumentDialog::onConfirmClicked);
}

void SplitDocumentDialog::applyThemeStyle()
{
    const doctoolstyle::Tokens tokens = doctoolstyle::makeTokens(theme_);
    doctoolstyle::applyPalette(this, tokens);
    setStyleSheet(doctoolstyle::baseStyleSheet(QStringLiteral("SplitDocumentDialog"), tokens));
}

void SplitDocumentDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    if (!isAncestorOf(QApplication::focusWidget())) {
        headingRadio_->setFocus(Qt::OtherFocusReason);
    }
}

SplitMode SplitDocumentDialog::mode() const
{
    if (linesRadio_->isChecked()) {
        return SplitMode::ByLineCount;
    }
    if (bytesRadio_->isChecked()) {
        return SplitMode::ByMaxBytes;
    }
    return SplitMode::ByHeadingLevel;
}

void SplitDocumentDialog::setMode(SplitMode mode)
{
    updatingControls_ = true;
    headingRadio_->setChecked(mode == SplitMode::ByHeadingLevel);
    linesRadio_->setChecked(mode == SplitMode::ByLineCount);
    bytesRadio_->setChecked(mode == SplitMode::ByMaxBytes);
    updatingControls_ = false;
    updateControlStates();
    refreshPreview();
}

void SplitDocumentDialog::setHeadingLevel(int level)
{
    const int clamped = qBound(1, level, 6);
    const int idx = headingLevelCombo_->findData(clamped);
    {
        QSignalBlocker blocker(headingLevelCombo_);
        headingLevelCombo_->setCurrentIndex(idx >= 0 ? idx : 1);
    }
    refreshPreview();
}

int SplitDocumentDialog::headingLevel() const
{
    return headingLevelCombo_->currentData().toInt();
}

void SplitDocumentDialog::setLinesPerFile(int lines)
{
    {
        QSignalBlocker blocker(linesSpin_);
        linesSpin_->setValue(qBound(1, lines, 100000));
    }
    refreshPreview();
}

int SplitDocumentDialog::linesPerFile() const
{
    return linesSpin_->value();
}

void SplitDocumentDialog::setMaxBytes(int bytes)
{
    const int kb = qBound(1, (qMax(bytes, 1) + 512) / 1024, 65536);
    {
        QSignalBlocker blocker(maxBytesSpin_);
        maxBytesSpin_->setValue(kb);
    }
    refreshPreview();
}

int SplitDocumentDialog::maxBytes() const
{
    return maxBytesSpin_->value() * 1024;
}

void SplitDocumentDialog::setOutputDir(const QString& dir)
{
    if (outputDirEdit_->text() != dir) {
        QSignalBlocker blocker(outputDirEdit_);
        outputDirEdit_->setText(dir);
    }
    refreshPreview();
}

QString SplitDocumentDialog::outputDir() const
{
    return outputDirEdit_->text().trimmed();
}

void SplitDocumentDialog::setFilePrefix(const QString& prefix)
{
    if (prefixEdit_->text() != prefix) {
        QSignalBlocker blocker(prefixEdit_);
        prefixEdit_->setText(prefix);
    }
    refreshPreview();
}

QString SplitDocumentDialog::filePrefix() const
{
    return prefixEdit_->text();
}

void SplitDocumentDialog::setKeepPreambleSeparate(bool enabled)
{
    {
        QSignalBlocker blocker(preambleCheck_);
        preambleCheck_->setChecked(enabled);
    }
    refreshPreview();
}

bool SplitDocumentDialog::keepPreambleSeparate() const
{
    return preambleCheck_->isChecked();
}

void SplitDocumentDialog::setHeadingAsFilename(bool enabled)
{
    {
        QSignalBlocker blocker(headingFilenameCheck_);
        headingFilenameCheck_->setChecked(enabled);
    }
    refreshPreview();
}

bool SplitDocumentDialog::headingAsFilename() const
{
    return headingFilenameCheck_->isChecked();
}

void SplitDocumentDialog::setHeadingIncludedInPart(bool enabled)
{
    {
        QSignalBlocker blocker(headingKeepCheck_);
        headingKeepCheck_->setChecked(enabled);
    }
    refreshPreview();
}

bool SplitDocumentDialog::headingIncludedInPart() const
{
    return headingKeepCheck_->isChecked();
}

void SplitDocumentDialog::setAutoRename(bool enabled)
{
    if (autoRenameCheck_->isChecked() != enabled) {
        QSignalBlocker blocker(autoRenameCheck_);
        autoRenameCheck_->setChecked(enabled);
    }
    refreshPreview();
}

bool SplitDocumentDialog::autoRename() const
{
    return autoRenameCheck_->isChecked();
}

void SplitDocumentDialog::updateControlStates()
{
    const SplitMode m = mode();
    headingLevelCombo_->setEnabled(m == SplitMode::ByHeadingLevel);
    preambleCheck_->setEnabled(m == SplitMode::ByHeadingLevel);
    headingKeepCheck_->setEnabled(m == SplitMode::ByHeadingLevel);
    linesSpin_->setEnabled(m == SplitMode::ByLineCount);
    maxBytesSpin_->setEnabled(m == SplitMode::ByMaxBytes);
}

void SplitDocumentDialog::onModeChanged()
{
    if (updatingControls_) {
        return;
    }
    updateControlStates();
    schedulePreviewRefresh();
}

void SplitDocumentDialog::onOptionChanged()
{
    if (updatingControls_) {
        return;
    }
    schedulePreviewRefresh();
}

void SplitDocumentDialog::onOutputDirEdited()
{
    if (updatingControls_) {
        return;
    }
    schedulePreviewRefresh();
}

void SplitDocumentDialog::schedulePreviewRefresh()
{
    if (previewTimer_) {
        previewTimer_->start();
    }
}

void SplitDocumentDialog::onPreviewClicked()
{
    if (previewTimer_) {
        previewTimer_->stop();
    }
    refreshPreview();
}

void SplitDocumentDialog::onConfirmClicked()
{
    performSplit();
}

void SplitDocumentDialog::onPreviewTimerTimeout()
{
    refreshPreview();
}

void SplitDocumentDialog::onBrowseDirClicked()
{
    const QString current = resolveOutputDir();
    const QString startDir = current.isEmpty() ? QDir::homePath() : current;
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择拆分输出目录"), startDir);
    if (dir.isEmpty()) {
        return;
    }
    setOutputDir(dir);
}

SplitOptions SplitDocumentDialog::collectOptions() const
{
    SplitOptions o;
    o.mode = mode();
    o.headingLevel = headingLevelCombo_->currentData().toInt();
    o.linesPerFile = linesSpin_->value();
    o.maxBytes = maxBytesSpin_->value() * 1024;
    o.keepPreambleSeparate = preambleCheck_->isChecked();
    o.fileNamePrefix = prefixEdit_->text();
    o.useHeadingAsFilename = headingFilenameCheck_->isChecked();
    o.headingIncludedInPart = headingKeepCheck_->isChecked();
    return o;
}

QString SplitDocumentDialog::resolveOutputDir() const
{
    const QString text = outputDirEdit_->text().trimmed();
    if (text.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QFileInfo(text).absoluteFilePath());
}

QString SplitDocumentDialog::firstLineSummary(const QString& content) const
{
    int pos = 0;
    const int n = content.size();
    while (pos < n) {
        const int nl = content.indexOf(QLatin1Char('\n'), pos);
        const int lineEnd = nl < 0 ? n : nl;
        QString line = content.mid(pos, lineEnd - pos).trimmed();
        if (!line.isEmpty()) {
            if (line.startsWith(QLatin1Char('#'))) {
                int i = 0;
                while (i < line.size() && (line.at(i) == QLatin1Char('#') || line.at(i) == QLatin1Char(' '))) {
                    ++i;
                }
                const QString rest = line.mid(i).trimmed();
                if (!rest.isEmpty()) {
                    line = rest;
                }
            }
            line.replace(QLatin1Char('\t'), QLatin1Char(' '));
            if (line.size() > 60) {
                line = line.left(59) + QStringLiteral("…");
            }
            return line;
        }
        if (nl < 0) {
            break;
        }
        pos = nl + 1;
    }
    return QString();
}

SplitDocumentDialog::TargetPlan SplitDocumentDialog::planTargets(const SplitPlan& plan) const
{
    TargetPlan tp;
    const QString outDir = resolveOutputDir();
    const bool autoRename = autoRenameCheck_->isChecked();
    QSet<QString> usedNames;
    for (const SplitPart& part : plan.parts) {
        QString fileName = part.fileName;
        QString status = QStringLiteral("新建");
        if (!outDir.isEmpty()) {
            const QString targetPath = outDir + QLatin1Char('/') + fileName;
            bool conflict = QFileInfo::exists(targetPath) || usedNames.contains(fileName.toLower());
            if (conflict && autoRename) {
                const QFileInfo fi(fileName);
                const QString stem = fi.completeBaseName();
                const QString suffix = fi.suffix().isEmpty() ? QStringLiteral("md") : fi.suffix();
                int n = 2;
                QString candidate;
                while (true) {
                    candidate = QStringLiteral("%1-%2.%3").arg(stem).arg(n++).arg(suffix);
                    if (!usedNames.contains(candidate.toLower())
                        && !QFileInfo::exists(outDir + QLatin1Char('/') + candidate)) {
                        break;
                    }
                }
                fileName = candidate;
                status = QStringLiteral("自动重命名");
            } else if (conflict) {
                status = QFileInfo(targetPath).isDir() ? QStringLiteral("同名目录")
                                                       : QStringLiteral("将覆盖");
            }
        }
        usedNames.insert(fileName.toLower());
        tp.fileNames.append(fileName);
        tp.statuses.append(status);
    }
    return tp;
}

void SplitDocumentDialog::populatePreview(const SplitPlan& plan, const TargetPlan& targets)
{
    const int visibleRows = qMin(plan.parts.size(), kMaxPreviewRows);
    previewTable_->clearContents();
    previewTable_->setRowCount(visibleRows);
    for (int i = 0; i < visibleRows; ++i) {
        const SplitPart& part = plan.parts.at(i);
        auto setCell = [this, i](int col, const QString& text, int align) {
            auto* item = new QTableWidgetItem(text);
            item->setTextAlignment(align | Qt::AlignVCenter);
            item->setToolTip(text);
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            previewTable_->setItem(i, col, item);
        };
        setCell(0, QString::number(i + 1), Qt::AlignRight);
        setCell(1, targets.fileNames.value(i), Qt::AlignLeft);
        setCell(2, QStringLiteral("%1–%2").arg(part.startLine).arg(part.endLine), Qt::AlignRight);
        setCell(3, formatSplitSize(part.bytes), Qt::AlignRight);
        setCell(4, firstLineSummary(part.content), Qt::AlignLeft);
        setCell(5, targets.statuses.value(i), Qt::AlignCenter);
    }
}

bool SplitDocumentDialog::refreshPreview()
{
    currentPlan_ = splitMarkdownDocument(content_, collectOptions());
    if (!currentPlan_.ok) {
        previewTable_->clearContents();
        previewTable_->setRowCount(0);
        summaryLabel_->setText(QStringLiteral("无法生成拆分计划"));
        setError(currentPlan_.error);
        setInfo(QString());
        return false;
    }
    const TargetPlan targets = planTargets(currentPlan_);
    populatePreview(currentPlan_, targets);

    qint64 totalBytes = 0;
    for (const SplitPart& part : currentPlan_.parts) {
        totalBytes += part.bytes;
    }
    int overwriteCount = 0;
    int renameCount = 0;
    int dirConflictCount = 0;
    for (const QString& status : targets.statuses) {
        if (status == QStringLiteral("将覆盖")) {
            ++overwriteCount;
        } else if (status == QStringLiteral("自动重命名")) {
            ++renameCount;
        } else if (status == QStringLiteral("同名目录")) {
            ++dirConflictCount;
        }
    }
    QString summary = QStringLiteral("将生成 %1 个文件 · 共 %2")
                          .arg(currentPlan_.parts.size())
                          .arg(formatSplitSize(totalBytes));
    if (overwriteCount > 0) {
        summary += QStringLiteral(" · 将覆盖 %1 个已有文件").arg(overwriteCount);
    }
    if (renameCount > 0) {
        summary += QStringLiteral(" · %1 个同名文件自动重命名").arg(renameCount);
    }
    if (dirConflictCount > 0) {
        summary += QStringLiteral(" · %1 个同名目录冲突").arg(dirConflictCount);
    }
    if (currentPlan_.parts.size() > kMaxPreviewRows) {
        summary += QStringLiteral(" · 表格仅显示前 %1 个").arg(kMaxPreviewRows);
    }
    const QString dir = resolveOutputDir();
    summary += dir.isEmpty() ? QStringLiteral(" · 请选择输出目录")
                             : QStringLiteral(" · 输出到 %1").arg(dir);
    summaryLabel_->setText(summary);
    setError(QString());
    setInfo(currentPlan_.warning);
    return true;
}

void SplitDocumentDialog::setError(const QString& message)
{
    if (!errorLabel_ || !errorBanner_) {
        return;
    }
    errorLabel_->setText(message);
    errorBanner_->setVisible(!message.isEmpty());
}

void SplitDocumentDialog::setInfo(const QString& message)
{
    if (!infoLabel_) {
        return;
    }
    infoLabel_->setText(message);
    infoLabel_->setVisible(!message.isEmpty());
}

QString SplitDocumentDialog::errorText() const
{
    return errorLabel_ ? errorLabel_->text() : QString();
}

QString SplitDocumentDialog::summaryText() const
{
    return summaryLabel_ ? summaryLabel_->text() : QString();
}

int SplitDocumentDialog::previewRowCount() const
{
    return previewTable_ ? previewTable_->rowCount() : 0;
}

int SplitDocumentDialog::askOverwriteConfirmation(int count, const QStringList& names)
{
    QStringList displayNames;
    for (const QString& name : names) {
        displayNames.append(QFileInfo(name).fileName());
    }
    QString informative;
    const int maxShown = 6;
    for (int i = 0; i < qMin(displayNames.size(), maxShown); ++i) {
        if (!informative.isEmpty()) {
            informative += QLatin1Char('\n');
        }
        informative += displayNames.at(i);
    }
    if (displayNames.size() > maxShown) {
        informative += QStringLiteral("\n… 以及另外 %1 个文件").arg(displayNames.size() - maxShown);
    }
    QMessageBox box(QMessageBox::Question, QStringLiteral("确认覆盖"),
                    QStringLiteral("将覆盖 %1 个已存在的文件，是否继续？").arg(count),
                    QMessageBox::NoButton, this);
    box.setInformativeText(QStringLiteral("将被覆盖的文件：\n") + informative);
    QPushButton* overwriteButton = box.addButton(QStringLiteral("覆盖"), QMessageBox::AcceptRole);
    QPushButton* cancelButton = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(cancelButton);
    box.exec();
    return box.clickedButton() == overwriteButton ? 1 : 0;
}

bool SplitDocumentDialog::performSplit()
{
    createdFiles_.clear();
    overwrittenFiles_.clear();
    generatedFiles_.clear();
    generatedDirectory_.clear();

    if (!refreshPreview()) {
        return false;
    }
    const SplitPlan plan = currentPlan_;
    const QString rawDir = outputDirEdit_->text().trimmed();
    if (rawDir.isEmpty()) {
        setError(QStringLiteral("请选择输出目录"));
        return false;
    }
    const QString outDir = resolveOutputDir();
    const QFileInfo dirInfo(outDir);
    if (dirInfo.exists()) {
        if (!dirInfo.isDir()) {
            setError(QStringLiteral("输出路径不是目录：%1").arg(outDir));
            return false;
        }
    } else if (!QDir().mkpath(outDir)) {
        setError(QStringLiteral("无法创建输出目录：%1").arg(outDir));
        return false;
    }
    if (!QFileInfo(outDir).isWritable()) {
        setError(QStringLiteral("输出目录不可写：%1").arg(outDir));
        return false;
    }

    const TargetPlan targets = planTargets(plan);
    const bool autoRename = autoRenameCheck_->isChecked();
    QStringList existingTargets;
    if (!autoRename) {
        for (const QString& name : targets.fileNames) {
            const QString target = outDir + QLatin1Char('/') + name;
            if (QFileInfo::exists(target)) {
                existingTargets.append(target);
            }
        }
        if (!existingTargets.isEmpty()) {
            ++overwritePromptCount_;
            int answer = overwriteAnswerForTesting_;
            if (answer < 0) {
                answer = askOverwriteConfirmation(existingTargets.size(), existingTargets);
            }
            if (answer <= 0) {
                setInfo(QStringLiteral("已取消覆盖操作，未写入任何文件。"));
                return false;
            }
        }
    }

    for (int i = 0; i < plan.parts.size(); ++i) {
        const QString target = outDir + QLatin1Char('/') + targets.fileNames.at(i);
        const bool existed = QFileInfo::exists(target);
        QString writeError;
        if (!writeTextFileAtomic(target, plan.parts.at(i).content, &writeError)) {
            const int overwrittenCount = overwrittenFiles_.size();
            const int newCount = createdFiles_.size();
            const int writtenCount = overwrittenCount + newCount;
            QStringList cleanupFailed;
            for (const QString& f : createdFiles_) {
                if (QFileInfo::exists(f) && !QFile::remove(f)) {
                    cleanupFailed.append(f);
                }
            }
            createdFiles_ = cleanupFailed;
            QString msg = QStringLiteral("拆分失败（已写入 %1 / %2 个文件")
                              .arg(writtenCount)
                              .arg(plan.parts.size());
            if (newCount > 0) {
                if (cleanupFailed.isEmpty()) {
                    msg += QStringLiteral("，已清理本次新建的 %1 个文件").arg(newCount);
                } else {
                    msg += QStringLiteral("，%1 个新建文件无法清理：%2")
                               .arg(cleanupFailed.size())
                               .arg(cleanupFailed.join(QStringLiteral("、")));
                }
            }
            if (overwrittenCount > 0) {
                msg += QStringLiteral("，已覆盖的 %1 个文件保持写入").arg(overwrittenCount);
            }
            msg += QStringLiteral("）：");
            msg += writeError.isEmpty() ? QStringLiteral("写入失败") : writeError;
            setError(msg);
            generatedFiles_.clear();
            return false;
        }
        if (existed) {
            overwrittenFiles_.append(target);
        } else {
            createdFiles_.append(target);
        }
        generatedFiles_.append(target);
    }

    generatedDirectory_ = outDir;
    setError(QString());
    accept();
    return true;
}

} // namespace qingmo
