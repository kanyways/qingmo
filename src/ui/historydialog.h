// QingMo - 文档本地历史版本时间线对话框
#pragma once

#include "knowledge/historystore.h"

#include <QColor>
#include <QDialog>
#include <QVector>

class QEvent;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QShowEvent;
class QStackedWidget;
class QFrame;

namespace qingmo {

struct Theme;

/** 历史版本对话框使用的调色板快照（由主题或控件调色板推导，保证亮/暗主题对比度）。 */
struct HistoryDialogColors {
    /** 窗口背景。 */
    QColor windowBg;
    /** 面板/列表卡片背景。 */
    QColor panelBg;
    /** 通用边框。 */
    QColor border;
    /** 主文字。 */
    QColor text;
    /** 弱化文字（说明、摘要、元信息）。 */
    QColor muted;
    /** 强调色（按钮底色、焦点环）。 */
    QColor accent;
    /** 强调色上的文字。 */
    QColor accentText;
    /** 强调色柔和底（选中项、标签胶囊）。 */
    QColor accentSoft;
    /** 面板背景上的强调色文字。 */
    QColor accentOnPanel;
    /** 悬停背景。 */
    QColor hover;
    /** 选中项主文字。 */
    QColor selectedText;
    /** 预览区背景。 */
    QColor editorBg;
    /** 预览区文字。 */
    QColor editorText;
    /** 预览区选中背景。 */
    QColor selectionBg;
    /** 危险操作文字（删除/清空）。 */
    QColor danger;
    /** 危险操作悬停背景。 */
    QColor dangerBg;
    /** 危险操作悬停边框。 */
    QColor dangerBorder;
    /** 是否为深色主题。 */
    bool dark = false;
};

/** 历史版本时间线条目绘制委托（卡片式两行布局，随主题配色）。 */
class HistoryItemDelegate;

/**
 * 文档本地历史版本时间线对话框。
 *
 * 左侧按时间倒序展示该文档的历史版本（本地时间、大小、标签或哈希短码），
 * 右侧只读预览选中版本正文；支持恢复、删除单版本、清空历史与刷新。
 * 恢复不直接写盘，而是发出 restoreRequested 由主窗口载入当前标签页；
 * 删除/清空带确认框，Esc 关闭，控件均提供 accessibleName 与 toolTip。
 *
 * store 不归对话框所有，调用方需保证其生命周期覆盖对话框；store 未打开时
 * refresh() 会尝试打开并在失败时显示中文错误态，不崩溃。
 */
class HistoryDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造历史版本对话框。
     * @param documentPath 文档路径（内部使用 HistoryStore 规范化）。
     * @param store 历史版本存储；可为 nullptr（显示不可用错误态）。
     * @param parent 父窗口。
     */
    explicit HistoryDialog(const QString& documentPath, HistoryStore* store, QWidget* parent = nullptr);
    ~HistoryDialog() override;

    /** 重新读取历史版本时间线并尽量保持当前选中项。 */
    void refresh();

    /** 应用指定主题调色板（只设置对话框局部样式，不修改全局样式表）。 */
    void setTheme(const Theme& theme);

    /** 返回规范化后的文档路径。 */
    QString documentPath() const;

    /** 返回当前选中的版本 id；无选中或处于空态/错误态时返回 0。 */
    qint64 selectedVersionId() const;

    /**
     * 读取指定版本并发出 restoreRequested（不写入文件）。
     * @return 读取并发出信号成功返回 true；失败时在状态区显示中文错误并返回 false。
     */
    bool restoreVersion(qint64 versionId);

    /**
     * 删除指定版本并刷新时间线。
     * @param versionId 版本 id。
     * @param confirm 为 true 时先弹出确认框；程序化调用可传 false。
     * @return 删除成功返回 true。
     */
    bool deleteVersion(qint64 versionId, bool confirm = true);

    /**
     * 清空当前文档的全部历史版本并刷新时间线。
     * @param confirm 为 true 时先弹出确认框。
     * @return 实际删除数量；用户取消返回 0；失败返回 -1。
     */
    int clearHistory(bool confirm = true);

signals:
    /** 用户请求恢复指定版本时发出（携带完整正文）；由主窗口负责载入标签并确认覆盖。 */
    void restoreRequested(qint64 versionId, const QString& content);

protected:
    /** 调色板/样式变化时刷新配色与图标。 */
    void changeEvent(QEvent* event) override;
    /** 显示时刷新图标并让列表获得初始焦点。 */
    void showEvent(QShowEvent* event) override;

private:
    /** 构建控件、布局、信号连接与 Tab 顺序。 */
    void buildUi();
    /** 应用当前配色（显式主题或控件调色板）到局部 QSS、委托与图标。 */
    void applyColors();
    /** 由主题推导配色并保证主要文字对比度。 */
    HistoryDialogColors colorsFromTheme(const Theme& theme) const;
    /** 由控件调色板推导配色（未显式设置主题时使用）。 */
    HistoryDialogColors colorsFromPalette() const;
    /** 生成对话框局部 QSS。 */
    QString buildStyleSheet(const HistoryDialogColors& colors) const;
    /** 刷新按钮与空态图标颜色。 */
    void updateIcons();
    /** 切换为空态或错误态页面。 */
    void showMessageState(bool error, const QString& title, const QString& detail);
    /** 更新恢复/删除/清空按钮的可用状态。 */
    void updateActionButtons();
    /** 选中项变化时加载只读预览与元信息。 */
    void updateSelectedVersion();
    /** 设置底部状态文字与色调；空字符串时隐藏。 */
    void setStatusMessage(const QString& message, bool error = false);
    /** 更新顶部文件名与版本数量标签。 */
    void updateHeader();

    /** 外部历史存储（不拥有）。 */
    HistoryStore* store_ = nullptr;
    /** 规范化后的文档路径。 */
    QString documentPath_;
    /** 当前时间线（按时间倒序）。 */
    QVector<HistoryVersion> versions_;
    /** 当前预览内容是否读取成功。 */
    bool currentLoaded_ = false;
    /** 当前预览版本完整数据（用于预览元信息）。 */
    HistoryVersion currentVersion_;

    /** 对话框局部配色。 */
    HistoryDialogColors colors_;
    /** 是否由 setTheme 显式指定配色。 */
    bool hasTheme_ = false;
    /** 当前是否处于错误态。 */
    bool errorState_ = false;
    /** 正在应用内部样式表，避免递归响应样式变化。 */
    bool applyingStyle_ = false;

    /** 标题。 */
    QLabel* titleLabel_ = nullptr;
    /** 当前文档文件名。 */
    QLabel* docLabel_ = nullptr;
    /** 版本数量。 */
    QLabel* countLabel_ = nullptr;
    /** 列表/空态页面堆栈。 */
    QStackedWidget* listStack_ = nullptr;
    /** 时间线列表。 */
    QListWidget* list_ = nullptr;
    /** 空态/错误态页面。 */
    QFrame* emptyPage_ = nullptr;
    /** 空态/错误态图标。 */
    QLabel* emptyIconLabel_ = nullptr;
    /** 空态/错误态标题。 */
    QLabel* emptyLabel_ = nullptr;
    /** 空态/错误态说明。 */
    QLabel* emptyDetailLabel_ = nullptr;
    /** 预览区标题。 */
    QLabel* previewTitleLabel_ = nullptr;
    /** 预览区元信息。 */
    QLabel* previewMetaLabel_ = nullptr;
    /** 只读内容预览。 */
    QPlainTextEdit* preview_ = nullptr;
    /** 底部状态提示。 */
    QLabel* statusLabel_ = nullptr;
    /** 刷新按钮。 */
    QPushButton* refreshButton_ = nullptr;
    /** 恢复此版本按钮。 */
    QPushButton* restoreButton_ = nullptr;
    /** 删除此版本按钮。 */
    QPushButton* deleteButton_ = nullptr;
    /** 清空历史按钮。 */
    QPushButton* clearButton_ = nullptr;
    /** 关闭按钮。 */
    QPushButton* closeButton_ = nullptr;
    /** 列表绘制委托（由 list_ 管理生命周期）。 */
    HistoryItemDelegate* delegate_ = nullptr;
};

} // namespace qingmo
