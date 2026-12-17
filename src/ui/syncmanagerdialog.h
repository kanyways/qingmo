// QingMo - 同步与备份管理对话框（Local / WebDAV / Git）
#pragma once

#include "services/syncservice.h"
#include "theme.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QPair>

#include <atomic>
#include <memory>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QSettings;
class QSpinBox;
class QStackedWidget;
class QTreeWidget;
class QWidget;

namespace qingmo {

/**
 * 同步与备份管理对话框（objectName = SyncManagerDialog）。
 *
 * 左侧为同步配置（本地目录、目标类型 Local/WebDAV/Git、同步方向、冲突策略、
 * 资源/删除/上限等），右侧为同步计划列表与进度/结果摘要；底部提供测试连接、
 * 预览差异、开始同步、取消与关闭。同步/预览/连接测试均在 QtConcurrent 工作线程执行，
 * 进度通过队列调用回到 UI 线程；析构时取消并等待任务结束，避免跨线程访问 QWidget。
 *
 * 安全与持久化：WebDAV 密码仅保存在当前会话内存（`QLineEdit` Password 模式），
 * `saveConfig` 不写入密码并显式移除旧键；配置可注入 `QSettings` 读写。
 * 主题使用 `doctoolstyle` token 生成局部样式表与调色板，不修改全局主题。
 *
 * 主窗口接入示例：
 *   SyncManagerDialog dlg(theme, this);
 *   dlg.setWorkspacePath(workspaceDir);
 *   QSettings settings;
 *   dlg.loadConfig(&settings);
 *   dlg.exec();
 *   dlg.saveConfig(&settings);
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class SyncManagerDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造对话框。
     * @param theme 当前主题（亮/暗），用于局部样式表与调色板。
     * @param parent 父窗口。
     */
    explicit SyncManagerDialog(const Theme& theme, QWidget* parent = nullptr);
    ~SyncManagerDialog() override;

    /** 切换主题并重建局部样式表/调色板（保留当前计划显示）。 */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    const Theme& theme() const { return theme_; }

    /** 设置默认本地工作区目录（只更新本地目录输入框，不覆盖其他配置）。 */
    void setWorkspacePath(const QString& path);
    /** 返回当前本地目录输入框内容（去首尾空白）。 */
    QString workspacePath() const;

    /** 将配置载入界面控件（密码字段一并载入内存；不触发同步）。 */
    void setConfig(const SyncSettings& config);
    /** 读取界面控件当前配置（保留未在界面暴露的扩展/超时/manifest 字段）。 */
    SyncSettings config() const;

    /**
     * 校验当前界面输入（路径存在性、URL scheme、Git 分支/远端等）。
     * @param error 失败时写入中文错误原因。
     * @return 是否通过。
     */
    bool validateConfig(QString* error = nullptr) const;

    /**
     * 从 QSettings（group `sync`）载入非敏感配置；密码字段始终置空。
     * @param settings 注入的 QSettings（空则忽略）。
     */
    void loadConfig(QSettings* settings);
    /**
     * 保存非敏感配置到 QSettings（group `sync`）；密码不写入并显式移除旧键。
     * @param settings 注入的 QSettings（空则忽略）。
     */
    void saveConfig(QSettings* settings) const;

    /**
     * 注入测试用同步服务（空则恢复默认创建）；对话框会在每次任务前写入当前配置。
     * @param service 服务实例（共享所有权）。
     */
    void setServiceForTest(std::shared_ptr<SyncService> service);

    /** 是否有任务（测试连接/预览/同步）正在执行。 */
    bool isBusy() const { return busyOp_ != BusyOp::None; }
    /** 是否正在执行同步（取消按钮可用）。 */
    bool isSyncing() const { return busyOp_ == BusyOp::Sync; }
    /** 最近一次生成的同步计划。 */
    const SyncPlan& lastPlan() const { return lastPlan_; }
    /** 最近一次同步结果。 */
    const SyncResult& lastResult() const { return lastResult_; }
    /** 当前状态栏文本。 */
    QString statusText() const;
    /** 当前内联错误条文本（为空表示无错误）。 */
    QString errorText() const;
    /** 同步计划树控件（测试/无障碍查询）。 */
    QTreeWidget* planList() const { return planList_; }
    /** 进度条控件（测试/无障碍查询）。 */
    QProgressBar* progressBar() const { return progressBar_; }

public slots:
    /** 测试目标连接（异步；完成后发出 connectionTestFinished）。 */
    void testConnection();
    /** 预览差异并生成计划（异步；完成后发出 previewFinished）。 */
    void previewPlan();
    /** 开始同步（异步；完成后发出 syncFinished）。 */
    void startSync();
    /** 请求取消正在执行的同步。 */
    void cancelSync();

signals:
    /** 连接测试完成（message 为状态或错误说明）。 */
    void connectionTestFinished(bool ok, const QString& message);
    /** 计划预览完成（ok 表示计划是否成功生成）。 */
    void previewFinished(bool ok);
    /** 同步完成（ok 表示全部成功且未取消；message 为状态或错误说明）。 */
    void syncFinished(bool ok, const QString& message);
    /** 进度变化（current/total；total 为 0 表示阶段提示）。 */
    void progressChanged(int current, int total);

protected:
    /** 任务执行中禁止 Esc/关闭；空闲时按普通对话框拒绝。 */
    void reject() override;
    /** 任务执行中忽略窗口关闭事件。 */
    void closeEvent(QCloseEvent* event) override;

private:
    /** 当前异步任务类型。 */
    enum class BusyOp { None, TestConnection, Preview, Sync };

    /** 构建全部界面控件与信号连接。 */
    void buildUi();
    /** 生成并应用局部样式表与调色板。 */
    void applyThemeStyle();
    /** 根据目标类型切换栈式表单页面。 */
    void updateTargetPanel();
    /** 根据仓库策略启用/禁用独立仓库目录输入。 */
    void updateGitRepoEnabled();
    /** 根据忙碌状态刷新控件可用性。 */
    void updateControlsState();
    /** 刷新计划列表/空态显示。 */
    void refreshPlanView(const SyncPlan& plan);
    /** 设置忙碌状态并刷新控件可用性。 */
    void setBusy(BusyOp op);
    /** 准备本次任务使用的服务并配置回调/取消状态。 */
    std::shared_ptr<SyncService> prepareActiveService();
    /** 服务进度回调（UI 线程）。 */
    void onServiceProgress(const SyncProgress& progress);
    /** 预览任务完成。 */
    void onPlanWatcherFinished();
    /** 同步任务完成。 */
    void onSyncWatcherFinished();
    /** 连接测试完成。 */
    void onTestWatcherFinished();
    /** 清除配置错误（编辑时）。 */
    void onConfigEdited();
    /** 浏览本地目录。 */
    void onLocalBrowse();
    /** 浏览本地目标文件夹。 */
    void onTargetBrowse();
    /** 浏览独立 Git 仓库目录。 */
    void onGitRepoBrowse();
    /** 显示内联错误条（空串隐藏）。 */
    void showError(const QString& message);
    /** 清除内联错误条。 */
    void clearError();
    /** 更新状态文本。 */
    void setStatus(const QString& text);
    /** 更新摘要文本（空串隐藏）。 */
    void setSummary(const QString& text);
    /** 显示/隐藏密码切换。 */
    void onShowPasswordToggled(bool show);

    /** 当前主题。 */
    Theme theme_;
    /** 未在界面暴露的配置字段保留基底。 */
    SyncSettings baseConfig_;
    /** 当前忙碌任务类型。 */
    BusyOp busyOp_ = BusyOp::None;
    /** 取消按钮当前是否可用（点击一次后禁用）。 */
    bool cancelEnabled_ = true;
    /** 测试注入的服务（可空）。 */
    std::shared_ptr<SyncService> injectedService_;
    /** 当前任务使用的服务（持有至任务结束）。 */
    std::shared_ptr<SyncService> activeService_;
    /** 当前任务取消令牌（跨线程安全，覆盖开始后立即点击取消的竞态）。 */
    std::shared_ptr<std::atomic_bool> cancelToken_;
    /** 是否已有可展示的计划。 */
    bool hasPlan_ = false;
    /** 最近计划。 */
    SyncPlan lastPlan_;
    /** 最近结果。 */
    SyncResult lastResult_;
    /** 所有配置交互控件（忙碌时禁用）。 */
    QVector<QWidget*> configWidgets_;

    // 配置控件
    QScrollArea* configScroll_ = nullptr;
    QLineEdit* localDirEdit_ = nullptr;
    QPushButton* localBrowseButton_ = nullptr;
    QComboBox* targetTypeCombo_ = nullptr;
    QComboBox* directionCombo_ = nullptr;
    QWidget* targetStack_ = nullptr;
    QWidget* targetLocalPage_ = nullptr;
    QWidget* targetWebdavPage_ = nullptr;
    QWidget* targetGitPage_ = nullptr;
    QLineEdit* localTargetEdit_ = nullptr;
    QPushButton* localTargetBrowseButton_ = nullptr;
    QLineEdit* webdavUrlEdit_ = nullptr;
    QLineEdit* webdavUserEdit_ = nullptr;
    QLineEdit* webdavPasswordEdit_ = nullptr;
    QCheckBox* showPasswordCheck_ = nullptr;
    QLabel* passwordHintLabel_ = nullptr;
    QLineEdit* gitRemoteEdit_ = nullptr;
    QLineEdit* gitBranchEdit_ = nullptr;
    QComboBox* gitStrategyCombo_ = nullptr;
    QLineEdit* gitRepoDirEdit_ = nullptr;
    QPushButton* gitRepoBrowseButton_ = nullptr;
    QCheckBox* gitPullCheck_ = nullptr;
    QCheckBox* gitPushCheck_ = nullptr;
    QComboBox* conflictCombo_ = nullptr;
    QCheckBox* assetsCheck_ = nullptr;
    QCheckBox* propagateDeletionsCheck_ = nullptr;
    QSpinBox* maxFileSizeSpin_ = nullptr;
    QSpinBox* maxFileCountSpin_ = nullptr;

    // 计划与状态控件
    QLabel* planCountLabel_ = nullptr;
    QStackedWidget* planStack_ = nullptr;
    QLabel* planEmptyLabel_ = nullptr;
    QTreeWidget* planList_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
    QFrame* errorBanner_ = nullptr;
    QLabel* errorLabel_ = nullptr;

    // 操作按钮
    QPushButton* testButton_ = nullptr;
    QPushButton* previewButton_ = nullptr;
    QPushButton* startButton_ = nullptr;
    QPushButton* cancelButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;

    // 异步任务
    QFutureWatcher<SyncPlan> planWatcher_;
    QFutureWatcher<SyncResult> syncWatcher_;
    QFutureWatcher<QPair<bool, QString>> testWatcher_;
};

} // namespace qingmo
