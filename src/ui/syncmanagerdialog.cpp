// QingMo - 同步与备份管理对话框实现
#include "ui/syncmanagerdialog.h"

#include "ui/doctoolstyle.h"

#include <QBrush>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace qingmo {

namespace {

QLabel* makeLabel(QWidget* parent, const QString& text, const char* role)
{
    auto* label = new QLabel(text, parent);
    if (role) {
        label->setProperty("role", QString::fromLatin1(role));
    }
    return label;
}

QLabel* makeFieldLabel(QWidget* parent, const QString& text)
{
    QLabel* label = makeLabel(parent, text, "muted");
    label->setStyleSheet(QStringLiteral("font-size: 9pt;"));
    return label;
}

QString defaultPlanEmptyText()
{
    return QStringLiteral("配置好本地目录与目标后，点击“预览差异”查看同步计划。");
}

} // namespace

SyncManagerDialog::SyncManagerDialog(const Theme& theme, QWidget* parent)
    : QDialog(parent)
    , theme_(theme)
{
    setObjectName(QStringLiteral("SyncManagerDialog"));
    setWindowTitle(QStringLiteral("同步与备份"));
    setModal(true);
    setMinimumSize(640, 440);
    resize(760, 580);
    buildUi();
    applyThemeStyle();

    connect(&planWatcher_, &QFutureWatcher<SyncPlan>::finished, this,
            &SyncManagerDialog::onPlanWatcherFinished);
    connect(&syncWatcher_, &QFutureWatcher<SyncResult>::finished, this,
            &SyncManagerDialog::onSyncWatcherFinished);
    connect(&testWatcher_, &QFutureWatcher<QPair<bool, QString>>::finished, this,
            &SyncManagerDialog::onTestWatcherFinished);

    updateTargetPanel();
    updateControlsState();
    setStatus(QStringLiteral("就绪"));
}

SyncManagerDialog::~SyncManagerDialog()
{
    if (cancelToken_) {
        cancelToken_->store(true);
    }
    if (activeService_) {
        activeService_->requestCancel();
    }
    if (planWatcher_.isRunning()) {
        planWatcher_.waitForFinished();
    }
    if (syncWatcher_.isRunning()) {
        syncWatcher_.waitForFinished();
    }
    if (testWatcher_.isRunning()) {
        testWatcher_.waitForFinished();
    }
    if (activeService_) {
        activeService_->setProgressCallback(SyncService::ProgressCallback());
        activeService_->setCancelCallback(SyncService::CancelCallback());
    }
    cancelToken_.reset();
}

void SyncManagerDialog::buildUi()
{
    setAccessibleName(QStringLiteral("同步与备份"));
    setAccessibleDescription(
        QStringLiteral("将本地工作区文档备份到本地文件夹、WebDAV 或 Git，或在两端之间双向同步"));

    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    // 标题区
    QVBoxLayout* headerLayout = new QVBoxLayout();
    headerLayout->setContentsMargins(2, 0, 2, 0);
    headerLayout->setSpacing(2);
    auto* titleLabel = makeLabel(this, QStringLiteral("同步与备份"), "title");
    titleLabel->setObjectName(QStringLiteral("SyncTitleLabel"));
    auto* subtitleLabel = makeLabel(
        this, QStringLiteral("将工作区文档单向备份到远端，或在本地与远端之间双向同步。"), "muted");
    subtitleLabel->setObjectName(QStringLiteral("SyncSubtitleLabel"));
    subtitleLabel->setWordWrap(true);
    headerLayout->addWidget(titleLabel);
    headerLayout->addWidget(subtitleLabel);
    root->addLayout(headerLayout);

    // 主体两栏
    QHBoxLayout* contentLayout = new QHBoxLayout();
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(12);

    // ---- 左侧配置卡片（滚动区包裹，防止小窗口裁切） ----
    configScroll_ = new QScrollArea(this);
    configScroll_->setObjectName(QStringLiteral("SyncSettingsScroll"));
    configScroll_->setWidgetResizable(true);
    configScroll_->setFrameShape(QFrame::NoFrame);
    configScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    configScroll_->viewport()->setAutoFillBackground(false);
    auto* configContainer = new QWidget(configScroll_);
    configContainer->setObjectName(QStringLiteral("SyncSettingsContainer"));
    QVBoxLayout* containerLayout = new QVBoxLayout(configContainer);
    containerLayout->setContentsMargins(0, 0, 6, 0);
    containerLayout->setSpacing(0);

    auto* configCard = new QFrame(configContainer);
    configCard->setObjectName(QStringLiteral("SyncSettingsCard"));
    configCard->setProperty("card", true);
    QVBoxLayout* card = new QVBoxLayout(configCard);
    card->setContentsMargins(12, 10, 12, 10);
    card->setSpacing(5);

    auto registerConfig = [this](auto* widget) {
        configWidgets_.append(widget);
        return widget;
    };

    auto* configTitle = makeLabel(configCard, QStringLiteral("同步配置"), "section");
    configTitle->setObjectName(QStringLiteral("SyncSettingsSectionLabel"));
    card->addWidget(configTitle);

    // 本地目录
    card->addWidget(makeFieldLabel(configCard, QStringLiteral("本地目录")));
    QHBoxLayout* localRow = new QHBoxLayout();
    localRow->setContentsMargins(0, 0, 0, 0);
    localRow->setSpacing(6);
    localDirEdit_ = registerConfig(new QLineEdit(configCard));
    localDirEdit_->setObjectName(QStringLiteral("SyncLocalDirEdit"));
    localDirEdit_->setPlaceholderText(QStringLiteral("工作区文档所在目录"));
    localDirEdit_->setClearButtonEnabled(true);
    localDirEdit_->setAccessibleName(QStringLiteral("本地工作区目录"));
    localDirEdit_->setToolTip(QStringLiteral("要备份或双向同步的本地 Markdown 工作区目录"));
    localBrowseButton_ = registerConfig(new QPushButton(QStringLiteral("浏览…"), configCard));
    localBrowseButton_->setObjectName(QStringLiteral("SyncBrowseLocalButton"));
    localBrowseButton_->setAccessibleName(QStringLiteral("浏览本地目录"));
    localBrowseButton_->setToolTip(QStringLiteral("选择本地工作区目录"));
    localBrowseButton_->setAutoDefault(false);
    localRow->addWidget(localDirEdit_, 1);
    localRow->addWidget(localBrowseButton_);
    card->addLayout(localRow);

    // 目标类型 + 同步方向
    QHBoxLayout* typeRow = new QHBoxLayout();
    typeRow->setContentsMargins(0, 0, 0, 0);
    typeRow->setSpacing(10);
    QVBoxLayout* typeCol = new QVBoxLayout();
    typeCol->setSpacing(4);
    typeCol->addWidget(makeFieldLabel(configCard, QStringLiteral("目标位置")));
    targetTypeCombo_ = registerConfig(new QComboBox(configCard));
    targetTypeCombo_->setObjectName(QStringLiteral("SyncTargetTypeCombo"));
    targetTypeCombo_->addItem(QStringLiteral("本地文件夹"), static_cast<int>(SyncTargetType::LocalDirectory));
    targetTypeCombo_->addItem(QStringLiteral("WebDAV"), static_cast<int>(SyncTargetType::WebDav));
    targetTypeCombo_->addItem(QStringLiteral("Git"), static_cast<int>(SyncTargetType::Git));
    targetTypeCombo_->setAccessibleName(QStringLiteral("同步目标类型"));
    targetTypeCombo_->setToolTip(QStringLiteral("选择远端目标：本地文件夹、WebDAV 或 Git 仓库"));
    typeCol->addWidget(targetTypeCombo_);
    QVBoxLayout* directionCol = new QVBoxLayout();
    directionCol->setSpacing(4);
    directionCol->addWidget(makeFieldLabel(configCard, QStringLiteral("同步方向")));
    directionCombo_ = registerConfig(new QComboBox(configCard));
    directionCombo_->setObjectName(QStringLiteral("SyncDirectionCombo"));
    directionCombo_->addItem(QStringLiteral("备份（本地 → 远端）"), static_cast<int>(SyncDirection::Backup));
    directionCombo_->addItem(QStringLiteral("双向同步（远端 ↔ 本地）"), static_cast<int>(SyncDirection::TwoWay));
    directionCombo_->setAccessibleName(QStringLiteral("同步方向"));
    directionCombo_->setToolTip(QStringLiteral("备份为单向本地到远端；双向同步会下载远端修改并按策略处理冲突"));
    directionCol->addWidget(directionCombo_);
    typeRow->addLayout(typeCol, 1);
    typeRow->addLayout(directionCol, 1);
    card->addLayout(typeRow);

    // 目标类型按可见页面切换的表单容器（仅当前页面参与布局高度）
    targetStack_ = new QWidget(configCard);
    targetStack_->setObjectName(QStringLiteral("SyncTargetStack"));
    auto* targetStackLayout = new QVBoxLayout(targetStack_);
    targetStackLayout->setContentsMargins(0, 0, 0, 0);
    targetStackLayout->setSpacing(0);

    // Local 页面
    QWidget* localPage = new QWidget(targetStack_);
    targetLocalPage_ = localPage;
    localPage->setObjectName(QStringLiteral("SyncLocalTargetPage"));
    QHBoxLayout* targetRow = new QHBoxLayout(localPage);
    targetRow->setContentsMargins(0, 0, 0, 0);
    targetRow->setSpacing(8);
    QLabel* localTargetLabel = makeFieldLabel(localPage, QStringLiteral("目标文件夹"));
    localTargetLabel->setMinimumWidth(56);
    localTargetEdit_ = registerConfig(new QLineEdit(localPage));
    localTargetEdit_->setObjectName(QStringLiteral("SyncLocalTargetEdit"));
    localTargetEdit_->setPlaceholderText(QStringLiteral("同步目标文件夹（需已存在）"));
    localTargetEdit_->setClearButtonEnabled(true);
    localTargetEdit_->setAccessibleName(QStringLiteral("本地目标文件夹"));
    localTargetEdit_->setToolTip(QStringLiteral("备份/同步写入的本地目标文件夹，需已存在且可写"));
    localTargetBrowseButton_ = registerConfig(new QPushButton(QStringLiteral("浏览…"), localPage));
    localTargetBrowseButton_->setObjectName(QStringLiteral("SyncBrowseTargetButton"));
    localTargetBrowseButton_->setAccessibleName(QStringLiteral("浏览本地目标文件夹"));
    localTargetBrowseButton_->setToolTip(QStringLiteral("选择本地目标文件夹"));
    localTargetBrowseButton_->setAutoDefault(false);
    targetRow->addWidget(localTargetLabel);
    targetRow->addWidget(localTargetEdit_, 1);
    targetRow->addWidget(localTargetBrowseButton_);
    targetStackLayout->addWidget(localPage);

    // WebDAV 页面
    QWidget* webdavPage = new QWidget(targetStack_);
    targetWebdavPage_ = webdavPage;
    webdavPage->setObjectName(QStringLiteral("SyncWebdavPage"));
    QVBoxLayout* webdavLayout = new QVBoxLayout(webdavPage);
    webdavLayout->setContentsMargins(0, 0, 0, 0);
    webdavLayout->setSpacing(5);
    webdavLayout->addWidget(makeFieldLabel(webdavPage, QStringLiteral("WebDAV URL")));
    webdavUrlEdit_ = registerConfig(new QLineEdit(webdavPage));
    webdavUrlEdit_->setObjectName(QStringLiteral("SyncWebdavUrlEdit"));
    webdavUrlEdit_->setPlaceholderText(QStringLiteral("https://example.com/dav/"));
    webdavUrlEdit_->setClearButtonEnabled(true);
    webdavUrlEdit_->setAccessibleName(QStringLiteral("WebDAV URL"));
    webdavUrlEdit_->setToolTip(QStringLiteral("WebDAV 基础地址，支持 http:// 或 https://，中文路径会自动百分号编码"));
    webdavLayout->addWidget(webdavUrlEdit_);
    QHBoxLayout* credRow = new QHBoxLayout();
    credRow->setContentsMargins(0, 0, 0, 0);
    credRow->setSpacing(8);
    QVBoxLayout* userCol = new QVBoxLayout();
    userCol->setSpacing(4);
    userCol->addWidget(makeFieldLabel(webdavPage, QStringLiteral("用户名")));
    webdavUserEdit_ = registerConfig(new QLineEdit(webdavPage));
    webdavUserEdit_->setObjectName(QStringLiteral("SyncWebdavUserEdit"));
    webdavUserEdit_->setPlaceholderText(QStringLiteral("可留空（匿名访问）"));
    webdavUserEdit_->setClearButtonEnabled(true);
    webdavUserEdit_->setAccessibleName(QStringLiteral("WebDAV 用户名"));
    webdavUserEdit_->setToolTip(QStringLiteral("HTTP Basic Auth 用户名；留空表示匿名访问"));
    userCol->addWidget(webdavUserEdit_);
    QVBoxLayout* passCol = new QVBoxLayout();
    passCol->setSpacing(4);
    passCol->addWidget(makeFieldLabel(webdavPage, QStringLiteral("密码")));
    QHBoxLayout* passRow = new QHBoxLayout();
    passRow->setContentsMargins(0, 0, 0, 0);
    passRow->setSpacing(6);
    webdavPasswordEdit_ = registerConfig(new QLineEdit(webdavPage));
    webdavPasswordEdit_->setObjectName(QStringLiteral("SyncWebdavPasswordEdit"));
    webdavPasswordEdit_->setEchoMode(QLineEdit::Password);
    webdavPasswordEdit_->setPlaceholderText(QStringLiteral("仅当前会话保存"));
    webdavPasswordEdit_->setAccessibleName(QStringLiteral("WebDAV 密码"));
    webdavPasswordEdit_->setToolTip(QStringLiteral("WebDAV 密码仅保存在当前会话内存，不写入磁盘或日志"));
    showPasswordCheck_ = registerConfig(new QCheckBox(QStringLiteral("显示"), webdavPage));
    showPasswordCheck_->setObjectName(QStringLiteral("SyncShowPasswordCheck"));
    showPasswordCheck_->setAccessibleName(QStringLiteral("显示密码"));
    showPasswordCheck_->setToolTip(QStringLiteral("切换密码输入框的明文/掩码显示"));
    passRow->addWidget(webdavPasswordEdit_, 1);
    passRow->addWidget(showPasswordCheck_);
    passCol->addLayout(passRow);
    credRow->addLayout(userCol, 1);
    credRow->addLayout(passCol, 1);
    webdavLayout->addLayout(credRow);
    passwordHintLabel_ = makeLabel(
        webdavPage, QStringLiteral("凭据仅保存在当前会话内存中，不会写入磁盘或日志。"), "muted");
    passwordHintLabel_->setObjectName(QStringLiteral("SyncWebdavHintLabel"));
    passwordHintLabel_->setWordWrap(true);
    webdavLayout->addWidget(passwordHintLabel_);
    targetStackLayout->addWidget(webdavPage);

    // Git 页面
    QWidget* gitPage = new QWidget(targetStack_);
    targetGitPage_ = gitPage;
    gitPage->setObjectName(QStringLiteral("SyncGitPage"));
    QVBoxLayout* gitLayout = new QVBoxLayout(gitPage);
    gitLayout->setContentsMargins(0, 0, 0, 0);
    gitLayout->setSpacing(5);
    QHBoxLayout* gitTopRow = new QHBoxLayout();
    gitTopRow->setContentsMargins(0, 0, 0, 0);
    gitTopRow->setSpacing(8);
    QVBoxLayout* remoteCol = new QVBoxLayout();
    remoteCol->setSpacing(4);
    remoteCol->addWidget(makeFieldLabel(gitPage, QStringLiteral("远端 URL（可选）")));
    gitRemoteEdit_ = registerConfig(new QLineEdit(gitPage));
    gitRemoteEdit_->setObjectName(QStringLiteral("SyncGitRemoteEdit"));
    gitRemoteEdit_->setPlaceholderText(QStringLiteral("留空仅本地提交；认证交给系统 Git"));
    gitRemoteEdit_->setClearButtonEnabled(true);
    gitRemoteEdit_->setAccessibleName(QStringLiteral("Git 远端 URL"));
    gitRemoteEdit_->setToolTip(QStringLiteral("可选 Git 远端地址；凭据由系统 credential helper / SSH 管理，不在 QingMo 内保存"));
    remoteCol->addWidget(gitRemoteEdit_);
    QVBoxLayout* branchCol = new QVBoxLayout();
    branchCol->setSpacing(4);
    branchCol->addWidget(makeFieldLabel(gitPage, QStringLiteral("分支")));
    gitBranchEdit_ = registerConfig(new QLineEdit(gitPage));
    gitBranchEdit_->setObjectName(QStringLiteral("SyncGitBranchEdit"));
    gitBranchEdit_->setText(QStringLiteral("main"));
    gitBranchEdit_->setAccessibleName(QStringLiteral("Git 分支"));
    gitBranchEdit_->setToolTip(QStringLiteral("初始化仓库与推送使用的分支名"));
    branchCol->addWidget(gitBranchEdit_);
    gitTopRow->addLayout(remoteCol, 2);
    gitTopRow->addLayout(branchCol, 1);
    gitLayout->addLayout(gitTopRow);

    gitLayout->addWidget(makeFieldLabel(gitPage, QStringLiteral("仓库策略")));
    gitStrategyCombo_ = registerConfig(new QComboBox(gitPage));
    gitStrategyCombo_->setObjectName(QStringLiteral("SyncGitStrategyCombo"));
    gitStrategyCombo_->addItem(QStringLiteral("直接使用本地目录作为 Git 仓库"), 0);
    gitStrategyCombo_->addItem(QStringLiteral("使用独立 Git 仓库目录（镜像同步）"), 1);
    gitStrategyCombo_->setAccessibleName(QStringLiteral("Git 仓库策略"));
    gitStrategyCombo_->setToolTip(QStringLiteral("可直接在本地目录初始化仓库，或同步到独立仓库工作树目录"));
    gitLayout->addWidget(gitStrategyCombo_);

    gitLayout->addWidget(makeFieldLabel(gitPage, QStringLiteral("仓库目录")));
    QHBoxLayout* repoRow = new QHBoxLayout();
    repoRow->setContentsMargins(0, 0, 0, 0);
    repoRow->setSpacing(6);
    gitRepoDirEdit_ = registerConfig(new QLineEdit(gitPage));
    gitRepoDirEdit_->setObjectName(QStringLiteral("SyncGitRepoDirEdit"));
    gitRepoDirEdit_->setPlaceholderText(QStringLiteral("选择独立 Git 仓库目录"));
    gitRepoDirEdit_->setClearButtonEnabled(true);
    gitRepoDirEdit_->setAccessibleName(QStringLiteral("Git 仓库目录"));
    gitRepoDirEdit_->setToolTip(QStringLiteral("仅在“独立 Git 仓库目录”策略下生效"));
    gitRepoBrowseButton_ = registerConfig(new QPushButton(QStringLiteral("浏览…"), gitPage));
    gitRepoBrowseButton_->setObjectName(QStringLiteral("SyncBrowseGitRepoButton"));
    gitRepoBrowseButton_->setAccessibleName(QStringLiteral("浏览 Git 仓库目录"));
    gitRepoBrowseButton_->setToolTip(QStringLiteral("选择或创建独立 Git 仓库目录"));
    gitRepoBrowseButton_->setAutoDefault(false);
    repoRow->addWidget(gitRepoDirEdit_, 1);
    repoRow->addWidget(gitRepoBrowseButton_);
    gitLayout->addLayout(repoRow);

    QHBoxLayout* gitCheckRow = new QHBoxLayout();
    gitCheckRow->setContentsMargins(0, 0, 0, 0);
    gitCheckRow->setSpacing(10);
    gitPullCheck_ = registerConfig(new QCheckBox(QStringLiteral("同步前拉取 --rebase"), gitPage));
    gitPullCheck_->setObjectName(QStringLiteral("SyncGitPullCheck"));
    gitPullCheck_->setAccessibleName(QStringLiteral("同步前拉取远端"));
    gitPullCheck_->setToolTip(QStringLiteral("生成计划前执行 git pull --rebase origin <分支>；需要远端与已有分支"));
    gitPushCheck_ = registerConfig(new QCheckBox(QStringLiteral("同步后推送"), gitPage));
    gitPushCheck_->setObjectName(QStringLiteral("SyncGitPushCheck"));
    gitPushCheck_->setAccessibleName(QStringLiteral("同步后推送远端"));
    gitPushCheck_->setToolTip(QStringLiteral("提交后执行 git push origin HEAD:<分支>；需要远端 URL"));
    gitCheckRow->addWidget(gitPullCheck_);
    gitCheckRow->addWidget(gitPushCheck_);
    gitCheckRow->addStretch(1);
    gitLayout->addLayout(gitCheckRow);
    targetStackLayout->addWidget(gitPage);

    card->addWidget(targetStack_);

    // 冲突策略
    card->addWidget(makeFieldLabel(configCard, QStringLiteral("冲突策略")));
    conflictCombo_ = registerConfig(new QComboBox(configCard));
    conflictCombo_->setObjectName(QStringLiteral("SyncConflictPolicyCombo"));
    conflictCombo_->addItem(QStringLiteral("保留较新（按修改时间）"), static_cast<int>(ConflictPolicy::KeepNewest));
    conflictCombo_->addItem(QStringLiteral("保留本地"), static_cast<int>(ConflictPolicy::KeepLocal));
    conflictCombo_->addItem(QStringLiteral("保留远端"), static_cast<int>(ConflictPolicy::KeepRemote));
    conflictCombo_->addItem(QStringLiteral("保留双方（生成冲突副本）"), static_cast<int>(ConflictPolicy::RenameConflictCopy));
    conflictCombo_->setAccessibleName(QStringLiteral("冲突处理策略"));
    conflictCombo_->setToolTip(QStringLiteral("双向同步时双方都修改同一文件的处理方式"));
    card->addWidget(conflictCombo_);

    // 选项复选
    QHBoxLayout* optionRow = new QHBoxLayout();
    optionRow->setContentsMargins(0, 0, 0, 0);
    optionRow->setSpacing(10);
    assetsCheck_ = registerConfig(new QCheckBox(QStringLiteral("同步图片/附件资源"), configCard));
    assetsCheck_->setObjectName(QStringLiteral("SyncAssetsCheck"));
    assetsCheck_->setChecked(true);
    assetsCheck_->setAccessibleName(QStringLiteral("同步图片和附件资源"));
    assetsCheck_->setToolTip(QStringLiteral("除 Markdown 外同时同步图片、PDF 等附件"));
    propagateDeletionsCheck_ = registerConfig(new QCheckBox(QStringLiteral("传播删除"), configCard));
    propagateDeletionsCheck_->setObjectName(QStringLiteral("SyncPropagateDeletionsCheck"));
    propagateDeletionsCheck_->setChecked(false);
    propagateDeletionsCheck_->setAccessibleName(QStringLiteral("传播删除到另一端"));
    propagateDeletionsCheck_->setToolTip(
        QStringLiteral("默认关闭：删除不会同步。开启后仅当存活端相对基线未修改时才删除另一端对应文件"));
    optionRow->addWidget(assetsCheck_);
    optionRow->addWidget(propagateDeletionsCheck_);
    optionRow->addStretch(1);
    card->addLayout(optionRow);

    // 上限设置
    QHBoxLayout* limitsRow = new QHBoxLayout();
    limitsRow->setContentsMargins(0, 0, 0, 0);
    limitsRow->setSpacing(10);
    QVBoxLayout* sizeCol = new QVBoxLayout();
    sizeCol->setSpacing(4);
    sizeCol->addWidget(makeFieldLabel(configCard, QStringLiteral("单文件上限")));
    maxFileSizeSpin_ = registerConfig(new QSpinBox(configCard));
    maxFileSizeSpin_->setObjectName(QStringLiteral("SyncMaxFileSizeSpin"));
    maxFileSizeSpin_->setRange(1, 2048);
    maxFileSizeSpin_->setValue(50);
    maxFileSizeSpin_->setSuffix(QStringLiteral(" MB"));
    maxFileSizeSpin_->setAccessibleName(QStringLiteral("单文件大小上限（MB）"));
    maxFileSizeSpin_->setToolTip(QStringLiteral("超过该大小的文件将被跳过并记录告警"));
    sizeCol->addWidget(maxFileSizeSpin_);
    QVBoxLayout* countCol = new QVBoxLayout();
    countCol->setSpacing(4);
    countCol->addWidget(makeFieldLabel(configCard, QStringLiteral("文件数量上限")));
    maxFileCountSpin_ = registerConfig(new QSpinBox(configCard));
    maxFileCountSpin_->setObjectName(QStringLiteral("SyncMaxFileCountSpin"));
    maxFileCountSpin_->setRange(1, 1000000);
    maxFileCountSpin_->setValue(10000);
    maxFileCountSpin_->setAccessibleName(QStringLiteral("文件数量上限"));
    maxFileCountSpin_->setToolTip(QStringLiteral("单侧扫描文件数超过该上限时按路径排序截断并记录告警"));
    countCol->addWidget(maxFileCountSpin_);
    limitsRow->addLayout(sizeCol, 1);
    limitsRow->addLayout(countCol, 1);
    card->addLayout(limitsRow);

    auto* limitsHint = makeLabel(
        configCard,
        QStringLiteral("跳过隐藏/临时文件、符号链接与不支持格式。"),
        "muted");
    limitsHint->setObjectName(QStringLiteral("SyncLimitsHintLabel"));
    limitsHint->setWordWrap(true);
    limitsHint->setToolTip(QStringLiteral(
        "同步只包含 Markdown 与资源附件扩展名；隐藏文件、临时文件、符号链接与超限文件会被跳过并记录告警"));
    card->addWidget(limitsHint);

    containerLayout->addWidget(configCard);
    containerLayout->addStretch(1);
    configScroll_->setWidget(configContainer);

    // ---- 右侧：计划 + 状态 ----
    QVBoxLayout* rightLayout = new QVBoxLayout();
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(10);

    auto* planCard = new QFrame(this);
    planCard->setObjectName(QStringLiteral("SyncPlanCard"));
    planCard->setProperty("card", true);
    QVBoxLayout* planLayout = new QVBoxLayout(planCard);
    planLayout->setContentsMargins(14, 12, 14, 12);
    planLayout->setSpacing(8);
    QHBoxLayout* planHeader = new QHBoxLayout();
    planHeader->setContentsMargins(0, 0, 0, 0);
    planHeader->setSpacing(8);
    auto* planTitle = makeLabel(planCard, QStringLiteral("同步计划"), "section");
    planTitle->setObjectName(QStringLiteral("SyncPlanSectionLabel"));
    planCountLabel_ = makeLabel(planCard, QString(), "muted");
    planCountLabel_->setObjectName(QStringLiteral("SyncPlanCountLabel"));
    planHeader->addWidget(planTitle);
    planHeader->addStretch(1);
    planHeader->addWidget(planCountLabel_);
    planLayout->addLayout(planHeader);

    planStack_ = new QStackedWidget(planCard);
    planStack_->setObjectName(QStringLiteral("SyncPlanStack"));
    planEmptyLabel_ = makeLabel(planCard, defaultPlanEmptyText(), "muted");
    planEmptyLabel_->setObjectName(QStringLiteral("SyncPlanEmptyLabel"));
    planEmptyLabel_->setProperty("role", QStringLiteral("empty"));
    planEmptyLabel_->setAlignment(Qt::AlignCenter);
    planEmptyLabel_->setWordWrap(true);
    planEmptyLabel_->setMinimumHeight(90);
    planEmptyLabel_->setContentsMargins(12, 12, 12, 12);
    planEmptyLabel_->setAccessibleName(QStringLiteral("同步计划空态提示"));
    planList_ = new QTreeWidget(planCard);
    planList_->setObjectName(QStringLiteral("SyncPlanList"));
    planList_->setColumnCount(2);
    planList_->setHeaderLabels({QStringLiteral("文件"), QStringLiteral("操作")});
    planList_->setRootIsDecorated(false);
    planList_->setUniformRowHeights(true);
    planList_->setAlternatingRowColors(true);
    planList_->setSelectionMode(QAbstractItemView::SingleSelection);
    planList_->setSelectionBehavior(QAbstractItemView::SelectRows);
    planList_->setFocusPolicy(Qt::StrongFocus);
    planList_->setMinimumHeight(90);
    planList_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    planList_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    planList_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    planList_->setAccessibleName(QStringLiteral("同步计划列表"));
    planList_->setAccessibleDescription(
        QStringLiteral("列出将要上传、下载、删除或生成冲突副本的文件"));
    planList_->setToolTip(QStringLiteral("同步计划：悬停条目可查看原因与冲突副本路径"));
    planStack_->addWidget(planEmptyLabel_);
    planStack_->addWidget(planList_);
    planStack_->setCurrentWidget(planEmptyLabel_);
    planLayout->addWidget(planStack_, 1);
    rightLayout->addWidget(planCard, 1);

    auto* statusCard = new QFrame(this);
    statusCard->setObjectName(QStringLiteral("SyncStatusCard"));
    statusCard->setProperty("card", true);
    QVBoxLayout* statusLayout = new QVBoxLayout(statusCard);
    statusLayout->setContentsMargins(14, 10, 14, 10);
    statusLayout->setSpacing(6);
    progressBar_ = new QProgressBar(statusCard);
    progressBar_->setObjectName(QStringLiteral("SyncProgressBar"));
    progressBar_->setRange(0, 100);
    progressBar_->setValue(0);
    progressBar_->setTextVisible(false);
    progressBar_->setAccessibleName(QStringLiteral("同步进度"));
    progressBar_->setToolTip(QStringLiteral("同步任务进度（0–100）"));
    statusLabel_ = makeLabel(statusCard, QStringLiteral("就绪"), nullptr);
    statusLabel_->setObjectName(QStringLiteral("SyncStatusLabel"));
    statusLabel_->setWordWrap(true);
    statusLabel_->setAccessibleName(QStringLiteral("同步状态"));
    summaryLabel_ = makeLabel(statusCard, QString(), "muted");
    summaryLabel_->setObjectName(QStringLiteral("SyncSummaryLabel"));
    summaryLabel_->setWordWrap(true);
    summaryLabel_->setVisible(false);
    summaryLabel_->setAccessibleName(QStringLiteral("同步结果摘要"));
    statusLayout->addWidget(progressBar_);
    statusLayout->addWidget(statusLabel_);
    statusLayout->addWidget(summaryLabel_);
    rightLayout->addWidget(statusCard);

    contentLayout->addWidget(configScroll_, 5);
    contentLayout->addLayout(rightLayout, 4);
    root->addLayout(contentLayout, 1);

    // 错误条
    errorBanner_ = new QFrame(this);
    errorBanner_->setObjectName(QStringLiteral("SyncErrorBanner"));
    errorBanner_->setProperty("role", QStringLiteral("banner-error"));
    QHBoxLayout* errorLayout = new QHBoxLayout(errorBanner_);
    errorLayout->setContentsMargins(10, 7, 10, 7);
    errorLabel_ = makeLabel(errorBanner_, QString(), "error");
    errorLabel_->setObjectName(QStringLiteral("SyncErrorLabel"));
    errorLabel_->setWordWrap(true);
    errorLabel_->setAccessibleName(QStringLiteral("同步错误提示"));
    errorLayout->addWidget(errorLabel_);
    errorBanner_->setVisible(false);
    root->addWidget(errorBanner_);

    // 底部操作按钮
    QHBoxLayout* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 0, 0, 0);
    bottomRow->setSpacing(8);
    testButton_ = new QPushButton(QStringLiteral("测试连接"), this);
    testButton_->setObjectName(QStringLiteral("SyncTestConnectionButton"));
    testButton_->setAccessibleName(QStringLiteral("测试连接"));
    testButton_->setToolTip(QStringLiteral("按当前配置预检本地目录、WebDAV 或 Git 可用性"));
    testButton_->setAutoDefault(false);
    previewButton_ = new QPushButton(QStringLiteral("预览差异"), this);
    previewButton_->setObjectName(QStringLiteral("SyncPreviewButton"));
    previewButton_->setAccessibleName(QStringLiteral("预览差异"));
    previewButton_->setToolTip(QStringLiteral("生成同步计划并预览将执行的操作"));
    previewButton_->setAutoDefault(false);
    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    cancelButton_->setObjectName(QStringLiteral("SyncCancelButton"));
    cancelButton_->setAccessibleName(QStringLiteral("取消同步"));
    cancelButton_->setToolTip(QStringLiteral("取消正在执行的同步任务"));
    cancelButton_->setAutoDefault(false);
    cancelButton_->setEnabled(false);
    closeButton_ = new QPushButton(QStringLiteral("关闭"), this);
    closeButton_->setObjectName(QStringLiteral("SyncCloseButton"));
    closeButton_->setAccessibleName(QStringLiteral("关闭同步对话框"));
    closeButton_->setToolTip(QStringLiteral("关闭对话框（同步执行中不可关闭）"));
    closeButton_->setAutoDefault(false);
    startButton_ = new QPushButton(QStringLiteral("开始同步"), this);
    startButton_->setObjectName(QStringLiteral("SyncStartButton"));
    startButton_->setAccessibleName(QStringLiteral("开始同步"));
    startButton_->setToolTip(QStringLiteral("按当前配置执行备份或双向同步"));
    startButton_->setProperty("primary", true);
    startButton_->setDefault(true);
    startButton_->setAutoDefault(true);
    bottomRow->addWidget(testButton_);
    bottomRow->addWidget(previewButton_);
    bottomRow->addStretch(1);
    bottomRow->addWidget(cancelButton_);
    bottomRow->addWidget(closeButton_);
    bottomRow->addWidget(startButton_);
    root->addLayout(bottomRow);

    // Tab 顺序
    setTabOrder(localDirEdit_, localBrowseButton_);
    setTabOrder(localBrowseButton_, targetTypeCombo_);
    setTabOrder(targetTypeCombo_, directionCombo_);
    setTabOrder(directionCombo_, localTargetEdit_);
    setTabOrder(localTargetEdit_, localTargetBrowseButton_);
    setTabOrder(localTargetBrowseButton_, webdavUrlEdit_);
    setTabOrder(webdavUrlEdit_, webdavUserEdit_);
    setTabOrder(webdavUserEdit_, webdavPasswordEdit_);
    setTabOrder(webdavPasswordEdit_, showPasswordCheck_);
    setTabOrder(showPasswordCheck_, gitRemoteEdit_);
    setTabOrder(gitRemoteEdit_, gitBranchEdit_);
    setTabOrder(gitBranchEdit_, gitStrategyCombo_);
    setTabOrder(gitStrategyCombo_, gitRepoDirEdit_);
    setTabOrder(gitRepoDirEdit_, gitRepoBrowseButton_);
    setTabOrder(gitRepoBrowseButton_, gitPullCheck_);
    setTabOrder(gitPullCheck_, gitPushCheck_);
    setTabOrder(gitPushCheck_, conflictCombo_);
    setTabOrder(conflictCombo_, assetsCheck_);
    setTabOrder(assetsCheck_, propagateDeletionsCheck_);
    setTabOrder(propagateDeletionsCheck_, maxFileSizeSpin_);
    setTabOrder(maxFileSizeSpin_, maxFileCountSpin_);
    setTabOrder(maxFileCountSpin_, testButton_);
    setTabOrder(testButton_, previewButton_);
    setTabOrder(previewButton_, cancelButton_);
    setTabOrder(cancelButton_, closeButton_);
    setTabOrder(closeButton_, startButton_);

    // 信号连接
    connect(localBrowseButton_, &QPushButton::clicked, this, &SyncManagerDialog::onLocalBrowse);
    connect(localTargetBrowseButton_, &QPushButton::clicked, this,
            &SyncManagerDialog::onTargetBrowse);
    connect(gitRepoBrowseButton_, &QPushButton::clicked, this, &SyncManagerDialog::onGitRepoBrowse);
    connect(targetTypeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                updateTargetPanel();
                onConfigEdited();
            });
    connect(gitStrategyCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                updateGitRepoEnabled();
                onConfigEdited();
            });
    connect(showPasswordCheck_, &QCheckBox::toggled, this,
            &SyncManagerDialog::onShowPasswordToggled);
    connect(directionCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onConfigEdited(); });
    connect(conflictCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onConfigEdited(); });
    connect(localDirEdit_, &QLineEdit::textEdited, this, [this](const QString&) { onConfigEdited(); });
    connect(localTargetEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(webdavUrlEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(webdavUserEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(webdavPasswordEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(gitRemoteEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(gitBranchEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(gitRepoDirEdit_, &QLineEdit::textEdited, this,
            [this](const QString&) { onConfigEdited(); });
    connect(gitPullCheck_, &QCheckBox::toggled, this, [this](bool) { onConfigEdited(); });
    connect(gitPushCheck_, &QCheckBox::toggled, this, [this](bool) { onConfigEdited(); });
    connect(assetsCheck_, &QCheckBox::toggled, this, [this](bool) { onConfigEdited(); });
    connect(propagateDeletionsCheck_, &QCheckBox::toggled, this,
            [this](bool) { onConfigEdited(); });
    connect(maxFileSizeSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { onConfigEdited(); });
    connect(maxFileCountSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { onConfigEdited(); });
    connect(testButton_, &QPushButton::clicked, this, &SyncManagerDialog::testConnection);
    connect(previewButton_, &QPushButton::clicked, this, &SyncManagerDialog::previewPlan);
    connect(startButton_, &QPushButton::clicked, this, &SyncManagerDialog::startSync);
    connect(cancelButton_, &QPushButton::clicked, this, &SyncManagerDialog::cancelSync);
    connect(closeButton_, &QPushButton::clicked, this, &QDialog::reject);
}

void SyncManagerDialog::applyThemeStyle()
{
    const doctoolstyle::Tokens tokens = doctoolstyle::makeTokens(theme_);
    doctoolstyle::applyPalette(this, tokens);
    QString qss = doctoolstyle::baseStyleSheet(QStringLiteral("SyncManagerDialog"), tokens);
    qss += QStringLiteral(
        "QDialog#SyncManagerDialog QScrollArea#SyncSettingsScroll, "
        "QDialog#SyncManagerDialog QWidget#SyncSettingsContainer, "
        "QDialog#SyncManagerDialog QWidget#qt_scrollarea_viewport "
        "{ background: transparent; border: none; }\n");
    qss += QStringLiteral(
        "QDialog#SyncManagerDialog QProgressBar { background-color: %1; border: none; "
        "border-radius: 4px; min-height: 8px; max-height: 8px; text-align: center; "
        "color: transparent; }\n")
               .arg(doctoolstyle::hexColor(tokens.border));
    qss += QStringLiteral(
        "QDialog#SyncManagerDialog QProgressBar::chunk { background-color: %1; border-radius: 4px; }\n")
               .arg(doctoolstyle::hexColor(tokens.accent));
    qss += QStringLiteral("QDialog#SyncManagerDialog QLabel[role=\"empty\"] { color: %1; }\n")
               .arg(doctoolstyle::hexColor(tokens.muted));
    setStyleSheet(qss);
}

void SyncManagerDialog::setTheme(const Theme& theme)
{
    theme_ = theme;
    applyThemeStyle();
    if (hasPlan_) {
        refreshPlanView(lastPlan_);
    }
}

void SyncManagerDialog::setWorkspacePath(const QString& path)
{
    if (!localDirEdit_) {
        return;
    }
    const QString cleaned = path.trimmed().isEmpty() ? QString() : QDir::cleanPath(path.trimmed());
    localDirEdit_->setText(cleaned);
    localDirEdit_->setCursorPosition(0);
    clearError();
}

QString SyncManagerDialog::workspacePath() const
{
    return localDirEdit_ ? localDirEdit_->text().trimmed() : QString();
}

void SyncManagerDialog::setConfig(const SyncSettings& config)
{
    baseConfig_ = config;
    localDirEdit_->setText(config.localDir);
    localDirEdit_->setCursorPosition(0);
    targetTypeCombo_->setCurrentIndex(
        qMax(0, targetTypeCombo_->findData(static_cast<int>(config.targetType))));
    directionCombo_->setCurrentIndex(
        qMax(0, directionCombo_->findData(static_cast<int>(config.direction))));
    localTargetEdit_->setText(config.localTargetDir);
    localTargetEdit_->setCursorPosition(0);
    webdavUrlEdit_->setText(config.webdavUrl);
    webdavUserEdit_->setText(config.webdavUsername);
    webdavPasswordEdit_->setText(config.webdavPassword);
    webdavUrlEdit_->setCursorPosition(0);
    webdavUserEdit_->setCursorPosition(0);
    showPasswordCheck_->setChecked(false);
    webdavPasswordEdit_->setEchoMode(QLineEdit::Password);
    gitRemoteEdit_->setText(config.gitRemoteUrl);
    gitBranchEdit_->setText(config.gitBranch);
    gitRemoteEdit_->setCursorPosition(0);
    gitBranchEdit_->setCursorPosition(0);
    const bool independent = !config.gitRepoDir.trimmed().isEmpty();
    gitStrategyCombo_->setCurrentIndex(independent ? 1 : 0);
    gitRepoDirEdit_->setText(config.gitRepoDir);
    gitRepoDirEdit_->setCursorPosition(0);
    gitPullCheck_->setChecked(config.gitPullRebase);
    gitPushCheck_->setChecked(config.gitPush);
    conflictCombo_->setCurrentIndex(
        qMax(0, conflictCombo_->findData(static_cast<int>(config.conflictPolicy))));
    assetsCheck_->setChecked(config.syncAssets);
    propagateDeletionsCheck_->setChecked(config.propagateDeletions);
    int sizeMb = 50;
    if (config.maxFileSize > 0) {
        sizeMb = qBound(1, static_cast<int>((config.maxFileSize + 1024 * 1024 / 2) / (1024 * 1024)),
                        maxFileSizeSpin_->maximum());
    }
    maxFileSizeSpin_->setValue(sizeMb);
    int count = config.maxFileCount > 0 ? config.maxFileCount : 10000;
    maxFileCountSpin_->setValue(qBound(1, count, maxFileCountSpin_->maximum()));

    lastPlan_ = SyncPlan();
    lastResult_ = SyncResult();
    hasPlan_ = false;
    planList_->clear();
    planCountLabel_->clear();
    planEmptyLabel_->setText(defaultPlanEmptyText());
    planStack_->setCurrentWidget(planEmptyLabel_);
    setSummary(QString());
    clearError();
    updateTargetPanel();
    updateGitRepoEnabled();
    updateControlsState();
}

SyncSettings SyncManagerDialog::config() const
{
    SyncSettings c = baseConfig_;
    c.localDir = localDirEdit_->text().trimmed();
    c.targetType = static_cast<SyncTargetType>(targetTypeCombo_->currentData().toInt());
    c.direction = static_cast<SyncDirection>(directionCombo_->currentData().toInt());
    c.localTargetDir = localTargetEdit_->text().trimmed();
    c.webdavUrl = webdavUrlEdit_->text().trimmed();
    c.webdavUsername = webdavUserEdit_->text().trimmed();
    c.webdavPassword = webdavPasswordEdit_->text();
    c.gitRemoteUrl = gitRemoteEdit_->text().trimmed();
    c.gitBranch = gitBranchEdit_->text().trimmed();
    c.gitRepoDir =
        gitStrategyCombo_->currentData().toInt() == 1 ? gitRepoDirEdit_->text().trimmed() : QString();
    c.gitPullRebase = gitPullCheck_->isChecked();
    c.gitPush = gitPushCheck_->isChecked();
    c.conflictPolicy = static_cast<ConflictPolicy>(conflictCombo_->currentData().toInt());
    c.syncAssets = assetsCheck_->isChecked();
    c.propagateDeletions = propagateDeletionsCheck_->isChecked();
    c.maxFileSize = static_cast<qint64>(maxFileSizeSpin_->value()) * 1024LL * 1024LL;
    c.maxFileCount = maxFileCountSpin_->value();
    return c;
}

bool SyncManagerDialog::validateConfig(QString* error) const
{
    auto fail = [&](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    const SyncSettings c = config();
    const QString localDir = c.localDir.trimmed();
    if (localDir.isEmpty()) {
        return fail(QStringLiteral("请选择本地目录"));
    }
    const QFileInfo localInfo(localDir);
    if (!localInfo.exists()) {
        return fail(QStringLiteral("本地目录不存在：%1").arg(localDir));
    }
    if (!localInfo.isDir()) {
        return fail(QStringLiteral("本地目录不是文件夹：%1").arg(localDir));
    }
    if (!localInfo.isReadable()) {
        return fail(QStringLiteral("本地目录不可读：%1").arg(localDir));
    }
    if (c.maxFileSize <= 0) {
        return fail(QStringLiteral("单文件大小上限必须大于 0"));
    }
    if (c.maxFileCount <= 0) {
        return fail(QStringLiteral("文件数量上限必须大于 0"));
    }
    switch (c.targetType) {
    case SyncTargetType::LocalDirectory: {
        const QString target = c.localTargetDir.trimmed();
        if (target.isEmpty()) {
            return fail(QStringLiteral("请选择本地目标文件夹"));
        }
        const QFileInfo targetInfo(target);
        if (!targetInfo.exists()) {
            return fail(QStringLiteral("目标文件夹不存在：%1").arg(target));
        }
        if (!targetInfo.isDir()) {
            return fail(QStringLiteral("目标文件夹不是文件夹：%1").arg(target));
        }
        if (!targetInfo.isWritable()) {
            return fail(QStringLiteral("目标文件夹不可写：%1").arg(target));
        }
        if (targetInfo.canonicalFilePath() == localInfo.canonicalFilePath()) {
            return fail(QStringLiteral("目标文件夹不能与本地目录相同"));
        }
        break;
    }
    case SyncTargetType::WebDav: {
        QString urlError;
        if (!validateWebDavUrl(c.webdavUrl, &urlError)) {
            return fail(urlError);
        }
        break;
    }
    case SyncTargetType::Git: {
        QString gitError;
        if (!validateGitRemoteUrl(c.gitRemoteUrl, &gitError)) {
            return fail(gitError);
        }
        if (!validateGitBranchName(c.gitBranch, &gitError)) {
            return fail(gitError);
        }
        const QString repo = c.gitRepoDir.trimmed();
        if (!repo.isEmpty()) {
            const QFileInfo repoInfo(repo);
            if (repoInfo.exists() && !repoInfo.isDir()) {
                return fail(QStringLiteral("Git 仓库目录不是文件夹：%1").arg(repo));
            }
            if (!repoInfo.exists()) {
                const QString parent = QFileInfo(repo).absolutePath();
                const QFileInfo parentInfo(parent);
                if (!parentInfo.exists() || !parentInfo.isDir()) {
                    return fail(QStringLiteral("Git 仓库目录的上级目录不存在：%1").arg(parent));
                }
                if (!parentInfo.isWritable()) {
                    return fail(QStringLiteral("Git 仓库目录的上级目录不可写：%1").arg(parent));
                }
            } else if (!repoInfo.isWritable()) {
                return fail(QStringLiteral("Git 仓库目录不可写：%1").arg(repo));
            }
        }
        if (c.gitPush && c.gitRemoteUrl.trimmed().isEmpty()) {
            return fail(QStringLiteral("启用“同步后推送”需要填写 Git 远端 URL"));
        }
        if (c.gitPullRebase && c.gitRemoteUrl.trimmed().isEmpty()) {
            return fail(QStringLiteral("启用“同步前拉取”需要填写 Git 远端 URL"));
        }
        if (c.gitPush && c.gitBranch.trimmed().isEmpty()) {
            return fail(QStringLiteral("启用“同步后推送”需要填写 Git 分支"));
        }
        break;
    }
    }
    if (error) {
        error->clear();
    }
    return true;
}

void SyncManagerDialog::loadConfig(QSettings* settings)
{
    if (!settings) {
        return;
    }
    SyncSettings c;
    settings->beginGroup(QStringLiteral("sync"));
    c.localDir = settings->value(QStringLiteral("localDir"), c.localDir).toString();
    const int targetType = settings->value(QStringLiteral("targetType"), static_cast<int>(c.targetType)).toInt();
    if (targetType >= 0 && targetType <= 2) {
        c.targetType = static_cast<SyncTargetType>(targetType);
    }
    const int direction = settings->value(QStringLiteral("direction"), static_cast<int>(c.direction)).toInt();
    if (direction >= 0 && direction <= 1) {
        c.direction = static_cast<SyncDirection>(direction);
    }
    c.localTargetDir = settings->value(QStringLiteral("localTargetDir"), c.localTargetDir).toString();
    c.webdavUrl = settings->value(QStringLiteral("webdavUrl"), c.webdavUrl).toString();
    c.webdavUsername = settings->value(QStringLiteral("webdavUsername"), c.webdavUsername).toString();
    c.webdavPassword.clear();
    c.gitRemoteUrl = settings->value(QStringLiteral("gitRemoteUrl"), c.gitRemoteUrl).toString();
    c.gitBranch = settings->value(QStringLiteral("gitBranch"), c.gitBranch).toString();
    c.gitRepoDir = settings->value(QStringLiteral("gitRepoDir"), c.gitRepoDir).toString();
    c.gitPullRebase = settings->value(QStringLiteral("gitPullRebase"), c.gitPullRebase).toBool();
    c.gitPush = settings->value(QStringLiteral("gitPush"), c.gitPush).toBool();
    const int conflict = settings->value(QStringLiteral("conflictPolicy"), static_cast<int>(c.conflictPolicy)).toInt();
    if (conflict >= 0 && conflict <= 3) {
        c.conflictPolicy = static_cast<ConflictPolicy>(conflict);
    }
    c.propagateDeletions = settings->value(QStringLiteral("propagateDeletions"), c.propagateDeletions).toBool();
    c.syncAssets = settings->value(QStringLiteral("syncAssets"), c.syncAssets).toBool();
    const int defaultMb = static_cast<int>(c.maxFileSize / (1024 * 1024));
    const int sizeMb = settings->value(QStringLiteral("maxFileSizeMb"), defaultMb).toInt();
    if (sizeMb > 0) {
        c.maxFileSize = static_cast<qint64>(qBound(1, sizeMb, 2048)) * 1024LL * 1024LL;
    }
    const int maxCount = settings->value(QStringLiteral("maxFileCount"), c.maxFileCount).toInt();
    if (maxCount > 0) {
        c.maxFileCount = maxCount;
    }
    settings->endGroup();
    setConfig(c);
    webdavPasswordEdit_->clear();
}

void SyncManagerDialog::saveConfig(QSettings* settings) const
{
    if (!settings) {
        return;
    }
    const SyncSettings c = config();
    settings->beginGroup(QStringLiteral("sync"));
    settings->setValue(QStringLiteral("localDir"), c.localDir);
    settings->setValue(QStringLiteral("targetType"), static_cast<int>(c.targetType));
    settings->setValue(QStringLiteral("direction"), static_cast<int>(c.direction));
    settings->setValue(QStringLiteral("localTargetDir"), c.localTargetDir);
    settings->setValue(QStringLiteral("webdavUrl"), c.webdavUrl);
    settings->setValue(QStringLiteral("webdavUsername"), c.webdavUsername);
    settings->setValue(QStringLiteral("gitRemoteUrl"), c.gitRemoteUrl);
    settings->setValue(QStringLiteral("gitBranch"), c.gitBranch);
    settings->setValue(QStringLiteral("gitRepoDir"), c.gitRepoDir);
    settings->setValue(QStringLiteral("gitPullRebase"), c.gitPullRebase);
    settings->setValue(QStringLiteral("gitPush"), c.gitPush);
    settings->setValue(QStringLiteral("conflictPolicy"), static_cast<int>(c.conflictPolicy));
    settings->setValue(QStringLiteral("propagateDeletions"), c.propagateDeletions);
    settings->setValue(QStringLiteral("syncAssets"), c.syncAssets);
    settings->setValue(QStringLiteral("maxFileSizeMb"), maxFileSizeSpin_->value());
    settings->setValue(QStringLiteral("maxFileCount"), maxFileCountSpin_->value());
    // 安全：密码绝不落盘，同时清理旧版本可能残留的键
    settings->remove(QStringLiteral("webdavPassword"));
    settings->endGroup();
    settings->sync();
}

void SyncManagerDialog::setServiceForTest(std::shared_ptr<SyncService> service)
{
    injectedService_ = std::move(service);
}

void SyncManagerDialog::updateTargetPanel()
{
    if (!targetStack_ || !targetTypeCombo_ || !targetLocalPage_ || !targetWebdavPage_
        || !targetGitPage_) {
        return;
    }
    const int type = targetTypeCombo_->currentData().toInt();
    targetLocalPage_->setVisible(type == static_cast<int>(SyncTargetType::LocalDirectory));
    targetWebdavPage_->setVisible(type == static_cast<int>(SyncTargetType::WebDav));
    targetGitPage_->setVisible(type == static_cast<int>(SyncTargetType::Git));
    targetStack_->updateGeometry();
}

void SyncManagerDialog::updateGitRepoEnabled()
{
    if (!gitStrategyCombo_ || !gitRepoDirEdit_ || !gitRepoBrowseButton_) {
        return;
    }
    const bool busy = isBusy();
    const bool independent = gitStrategyCombo_->currentData().toInt() == 1;
    gitRepoDirEdit_->setEnabled(!busy && independent);
    gitRepoBrowseButton_->setEnabled(!busy && independent);
    gitRepoDirEdit_->setPlaceholderText(
        independent ? QStringLiteral("选择独立 Git 仓库目录")
                    : QStringLiteral("使用本地目录作为 Git 仓库"));
}

void SyncManagerDialog::updateControlsState()
{
    const bool busy = busyOp_ != BusyOp::None;
    for (QWidget* widget : configWidgets_) {
        if (widget) {
            widget->setEnabled(!busy);
        }
    }
    updateGitRepoEnabled();
    if (testButton_) {
        testButton_->setEnabled(!busy);
    }
    if (previewButton_) {
        previewButton_->setEnabled(!busy);
    }
    if (startButton_) {
        startButton_->setEnabled(!busy);
    }
    if (cancelButton_) {
        cancelButton_->setEnabled(busyOp_ == BusyOp::Sync && cancelEnabled_);
    }
    if (closeButton_) {
        closeButton_->setEnabled(!busy);
    }
}

void SyncManagerDialog::setBusy(BusyOp op)
{
    busyOp_ = op;
    cancelEnabled_ = true;
    updateControlsState();
}

std::shared_ptr<SyncService> SyncManagerDialog::prepareActiveService()
{
    std::shared_ptr<SyncService> service = injectedService_;
    if (!service) {
        service = std::make_shared<SyncService>(config());
    } else {
        service->setConfig(config());
    }
    cancelToken_ = std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_bool> token = cancelToken_;
    service->resetCancel();
    service->setCancelCallback([token]() { return token->load(); });
    service->setProgressCallback([this](const SyncProgress& progress) {
        QMetaObject::invokeMethod(
            this, [this, progress]() { onServiceProgress(progress); }, Qt::QueuedConnection);
    });
    return service;
}

void SyncManagerDialog::onServiceProgress(const SyncProgress& progress)
{
    if (!isBusy()) {
        return;
    }
    if (progress.total > 0) {
        const int percent = qBound(
            0, static_cast<int>((static_cast<qint64>(progress.current) * 100) / progress.total), 100);
        progressBar_->setValue(percent);
    }
    if (!progress.phase.isEmpty()) {
        if (!progress.path.isEmpty()) {
            setStatus(QStringLiteral("%1：%2").arg(progress.phase, progress.path));
        } else {
            setStatus(progress.phase);
        }
    }
    emit progressChanged(progress.current, progress.total);
}

void SyncManagerDialog::onShowPasswordToggled(bool show)
{
    webdavPasswordEdit_->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
}

void SyncManagerDialog::onConfigEdited()
{
    if (!isBusy()) {
        clearError();
    }
}

void SyncManagerDialog::onLocalBrowse()
{
    const QString start = localDirEdit_->text().trimmed().isEmpty()
        ? QDir::homePath()
        : localDirEdit_->text().trimmed();
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择本地工作区目录"),
                                                          start);
    if (!dir.isEmpty()) {
        setWorkspacePath(dir);
    }
}

void SyncManagerDialog::onTargetBrowse()
{
    const QString start = localTargetEdit_->text().trimmed().isEmpty()
        ? QDir::homePath()
        : localTargetEdit_->text().trimmed();
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择本地目标文件夹"),
                                                          start);
    if (!dir.isEmpty()) {
        localTargetEdit_->setText(QDir::cleanPath(dir));
        clearError();
    }
}

void SyncManagerDialog::onGitRepoBrowse()
{
    const QString start = gitRepoDirEdit_->text().trimmed().isEmpty()
        ? QDir::homePath()
        : gitRepoDirEdit_->text().trimmed();
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择独立 Git 仓库目录"),
                                                          start);
    if (!dir.isEmpty()) {
        gitRepoDirEdit_->setText(QDir::cleanPath(dir));
        clearError();
    }
}

void SyncManagerDialog::showError(const QString& message)
{
    if (!errorLabel_ || !errorBanner_) {
        return;
    }
    errorLabel_->setText(message);
    errorBanner_->setVisible(!message.isEmpty());
}

void SyncManagerDialog::clearError()
{
    showError(QString());
}

void SyncManagerDialog::setStatus(const QString& text)
{
    if (statusLabel_) {
        statusLabel_->setText(text);
    }
}

void SyncManagerDialog::setSummary(const QString& text)
{
    if (!summaryLabel_) {
        return;
    }
    summaryLabel_->setText(text);
    summaryLabel_->setVisible(!text.isEmpty());
}

QString SyncManagerDialog::statusText() const
{
    return statusLabel_ ? statusLabel_->text() : QString();
}

QString SyncManagerDialog::errorText() const
{
    return errorLabel_ ? errorLabel_->text() : QString();
}

void SyncManagerDialog::refreshPlanView(const SyncPlan& plan)
{
    if (!planList_ || !planStack_ || !planEmptyLabel_) {
        return;
    }
    const QSignalBlocker blocker(planList_);
    planList_->clear();
    if (plan.items.isEmpty()) {
        if (!plan.ok) {
            planEmptyLabel_->setText(plan.error.isEmpty() ? QStringLiteral("无法生成同步计划。")
                                                          : plan.error);
            planCountLabel_->setText(plan.cancelled ? QStringLiteral("已取消")
                                                    : QStringLiteral("生成失败"));
        } else {
            planEmptyLabel_->setText(plan.unchanged > 0
                                         ? QStringLiteral("两端内容一致，没有需要同步的更改。")
                                         : QStringLiteral("没有可同步的文件。"));
            planCountLabel_->setText(QStringLiteral("0 项操作"));
        }
        planStack_->setCurrentWidget(planEmptyLabel_);
        return;
    }
    const doctoolstyle::Tokens tokens = doctoolstyle::makeTokens(theme_);
    for (const SyncPlanItem& item : plan.items) {
        auto* row = new QTreeWidgetItem(planList_);
        row->setText(0, item.path);
        row->setText(1, syncActionDisplayName(item.action, item.isNew, item.conflict));
        QString tip = item.reason;
        if (!item.conflictPath.isEmpty()) {
            tip += QStringLiteral("\n冲突副本：%1").arg(item.conflictPath);
        }
        tip += QStringLiteral("\n路径：%1").arg(item.path);
        row->setToolTip(0, tip);
        row->setToolTip(1, tip);
        if (item.conflict) {
            row->setForeground(0, QBrush(tokens.warning));
            row->setForeground(1, QBrush(tokens.warning));
        }
    }
    planStack_->setCurrentWidget(planList_);
    planCountLabel_->setText(QStringLiteral("%1 项操作").arg(plan.items.size()));
}

void SyncManagerDialog::testConnection()
{
    if (isBusy()) {
        return;
    }
    clearError();
    QString error;
    if (!validateConfig(&error)) {
        setStatus(QStringLiteral("无法测试连接"));
        showError(error);
        emit connectionTestFinished(false, error);
        return;
    }
    setBusy(BusyOp::TestConnection);
    setStatus(QStringLiteral("正在测试连接…"));
    setSummary(QString());
    progressBar_->setValue(0);
    activeService_ = prepareActiveService();
    std::shared_ptr<SyncService> service = activeService_;
    testWatcher_.setFuture(QtConcurrent::run([service]() -> QPair<bool, QString> {
        QString detail;
        const bool ok = service->testConnection(&detail);
        return qMakePair(ok, detail);
    }));
}

void SyncManagerDialog::previewPlan()
{
    if (isBusy()) {
        return;
    }
    clearError();
    QString error;
    if (!validateConfig(&error)) {
        setStatus(QStringLiteral("无法生成同步计划"));
        showError(error);
        emit previewFinished(false);
        return;
    }
    setBusy(BusyOp::Preview);
    setStatus(QStringLiteral("正在生成同步计划…"));
    setSummary(QString());
    progressBar_->setValue(0);
    activeService_ = prepareActiveService();
    std::shared_ptr<SyncService> service = activeService_;
    planWatcher_.setFuture(QtConcurrent::run([service]() { return service->preparePlan(); }));
}

void SyncManagerDialog::startSync()
{
    if (isBusy()) {
        return;
    }
    clearError();
    QString validationError;
    if (!validateConfig(&validationError)) {
        setStatus(QStringLiteral("无法开始同步"));
        showError(validationError);
        emit syncFinished(false, validationError);
        return;
    }
    setBusy(BusyOp::Sync);
    setStatus(QStringLiteral("正在准备同步…"));
    setSummary(QString());
    progressBar_->setValue(0);
    lastPlan_ = SyncPlan();
    lastResult_ = SyncResult();
    hasPlan_ = false;
    planList_->clear();
    planCountLabel_->clear();
    planEmptyLabel_->setText(QStringLiteral("正在分析差异…"));
    planStack_->setCurrentWidget(planEmptyLabel_);
    summaryLabel_->setToolTip(QString());
    activeService_ = prepareActiveService();
    std::shared_ptr<SyncService> service = activeService_;
    syncWatcher_.setFuture(QtConcurrent::run([service]() -> SyncResult {
        const SyncPlan plan = service->preparePlan();
        if (plan.cancelled) {
            SyncResult r;
            r.cancelled = true;
            r.error = plan.error.isEmpty() ? QStringLiteral("已取消") : plan.error;
            r.items = plan.items;
            r.warnings = plan.warnings;
            r.skipped = plan.skipped;
            r.unchanged = plan.unchanged;
            r.conflicts = plan.conflicts;
            return r;
        }
        if (!plan.ok) {
            SyncResult r;
            r.ok = false;
            r.error = plan.error.isEmpty() ? QStringLiteral("无法生成同步计划") : plan.error;
            r.items = plan.items;
            r.warnings = plan.warnings;
            r.skipped = plan.skipped;
            r.unchanged = plan.unchanged;
            r.conflicts = plan.conflicts;
            r.failed = 1;
            return r;
        }
        return service->runSync(plan);
    }));
}

void SyncManagerDialog::cancelSync()
{
    if (busyOp_ != BusyOp::Sync || !activeService_) {
        return;
    }
    cancelEnabled_ = false;
    if (cancelToken_) {
        cancelToken_->store(true);
    }
    activeService_->requestCancel();
    setStatus(QStringLiteral("正在取消…"));
    updateControlsState();
}

void SyncManagerDialog::onTestWatcherFinished()
{
    if (!testWatcher_.isFinished()) {
        return;
    }
    const QPair<bool, QString> result = testWatcher_.result();
    const bool ok = result.first;
    const QString message = result.second;
    if (activeService_) {
        activeService_->setProgressCallback(SyncService::ProgressCallback());
        activeService_->setCancelCallback(SyncService::CancelCallback());
    }
    activeService_.reset();
    cancelToken_.reset();
    setBusy(BusyOp::None);
    if (ok) {
        clearError();
        setStatus(QStringLiteral("连接成功：%1").arg(message));
    } else {
        setStatus(QStringLiteral("连接测试失败"));
        showError(message.isEmpty() ? QStringLiteral("连接测试失败") : message);
    }
    emit connectionTestFinished(ok, message);
}

void SyncManagerDialog::onPlanWatcherFinished()
{
    if (!planWatcher_.isFinished()) {
        return;
    }
    const SyncPlan plan = planWatcher_.result();
    if (activeService_) {
        activeService_->setProgressCallback(SyncService::ProgressCallback());
        activeService_->setCancelCallback(SyncService::CancelCallback());
    }
    activeService_.reset();
    cancelToken_.reset();
    setBusy(BusyOp::None);
    lastPlan_ = plan;
    hasPlan_ = true;
    if (plan.cancelled) {
        setSummary(QString());
        planList_->clear();
        planCountLabel_->setText(QStringLiteral("已取消"));
        planEmptyLabel_->setText(QStringLiteral("同步计划已取消。"));
        planStack_->setCurrentWidget(planEmptyLabel_);
        setStatus(QStringLiteral("已取消"));
        clearError();
        emit previewFinished(false);
        return;
    }
    refreshPlanView(plan);
    if (!plan.ok) {
        setStatus(QStringLiteral("无法生成同步计划"));
        showError(plan.error.isEmpty() ? QStringLiteral("无法生成同步计划") : plan.error);
    } else {
        clearError();
        setStatus(plan.items.isEmpty() ? QStringLiteral("没有需要同步的更改")
                                       : QStringLiteral("同步计划已生成"));
        QString summary = QStringLiteral("计划 %1 项 · 跳过 %2 · 冲突 %3")
                              .arg(plan.items.size())
                              .arg(plan.skipped)
                              .arg(plan.conflicts);
        if (!plan.warnings.isEmpty()) {
            summary += QStringLiteral(" · 警告 %1").arg(plan.warnings.size());
        }
        setSummary(summary);
        summaryLabel_->setToolTip(plan.warnings.join('\n'));
    }
    emit previewFinished(plan.ok);
}

void SyncManagerDialog::onSyncWatcherFinished()
{
    if (!syncWatcher_.isFinished()) {
        return;
    }
    const SyncResult res = syncWatcher_.result();
    if (activeService_) {
        activeService_->setProgressCallback(SyncService::ProgressCallback());
        activeService_->setCancelCallback(SyncService::CancelCallback());
    }
    activeService_.reset();
    cancelToken_.reset();
    setBusy(BusyOp::None);
    lastResult_ = res;

    lastPlan_ = SyncPlan();
    lastPlan_.ok = !res.cancelled && res.failed == 0 && res.error.isEmpty();
    lastPlan_.cancelled = res.cancelled;
    lastPlan_.error = res.error;
    lastPlan_.direction = res.direction;
    lastPlan_.items = res.items;
    lastPlan_.skipped = res.skipped;
    lastPlan_.unchanged = res.unchanged;
    lastPlan_.conflicts = res.conflicts;
    lastPlan_.warnings = res.warnings;
    hasPlan_ = true;

    if (res.cancelled) {
        planList_->clear();
        planCountLabel_->setText(QStringLiteral("已取消"));
        planEmptyLabel_->setText(QStringLiteral("同步已取消，已完成的操作已写入同步清单。"));
        planStack_->setCurrentWidget(planEmptyLabel_);
    } else {
        refreshPlanView(lastPlan_);
    }

    const QString summary = QStringLiteral("新增 %1 · 更新 %2 · 删除 %3 · 冲突副本 %4 · 跳过 %5 · 失败 %6")
                                .arg(res.added)
                                .arg(res.updated)
                                .arg(res.deletedRemote + res.deletedLocal)
                                .arg(res.conflictCopies)
                                .arg(res.skipped)
                                .arg(res.failed);
    setSummary(summary);
    QStringList tipLines = res.warnings;
    for (const SyncIssue& issue : res.issues) {
        tipLines.append(issue.path.isEmpty() ? issue.message
                                             : QStringLiteral("%1：%2").arg(issue.path, issue.message));
    }
    summaryLabel_->setToolTip(tipLines.join('\n'));

    if (res.cancelled) {
        clearError();
        setStatus(QStringLiteral("同步已取消"));
        emit syncFinished(false, QStringLiteral("已取消"));
        return;
    }
    if (!res.ok) {
        showError(res.error.isEmpty() ? QStringLiteral("同步失败") : res.error);
        setStatus(res.failed > 0 ? QStringLiteral("同步完成，但有 %1 个失败项").arg(res.failed)
                                 : QStringLiteral("同步失败"));
        emit syncFinished(false, res.error.isEmpty() ? QStringLiteral("同步失败") : res.error);
        return;
    }
    clearError();
    progressBar_->setValue(100);
    QString message = QStringLiteral("同步完成");
    if (res.gitCommitted) {
        message += QStringLiteral(" · 已提交 Git");
    }
    if (res.gitPushed) {
        message += QStringLiteral(" · 已推送");
    }
    setStatus(message);
    emit syncFinished(true, message);
}

void SyncManagerDialog::reject()
{
    if (isBusy()) {
        return;
    }
    QDialog::reject();
}

void SyncManagerDialog::closeEvent(QCloseEvent* event)
{
    if (isBusy()) {
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

} // namespace qingmo
