// QingMo - 侧栏文件夹全文搜索面板
#pragma once

#include "search/foldersearch.h"

#include <QColor>
#include <QFutureWatcher>
#include <QPalette>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <atomic>
#include <memory>

class QCheckBox;
class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QResizeEvent;
class QTreeWidget;
class QTreeWidgetItem;
class QStringListModel;

namespace qingmo {

/** 搜索高亮配色（亮/暗两套，均保证匹配文字与高亮底对比度 >= 4.5）。 */
struct SearchHighlightPalette {
    /** 匹配片段背景色。 */
    QColor background;
    /** 匹配片段文字色。 */
    QColor foreground;
    /** 未匹配正文文字色。 */
    QColor text;
};

/**
 * 根据亮/暗模式返回结果摘要高亮配色。
 * @param palette 控件调色板（用于浅色主题文字色兜底）。
 * @param dark 是否为暗色主题。
 */
SearchHighlightPalette searchHighlightPalette(const QPalette& palette, bool dark);

/**
 * 生成带匹配高亮的安全 HTML 片段（所有文本经 HTML 转义）。
 *
 * 匹配范围由 findMatchRanges 按 options 的大小写/全词/正则规则计算；
 * 无匹配或查询为空时仅返回按 textColor 着色的转义文本。
 * @param text 待展示的摘要文本（已经过裁剪的 lineText）。
 * @param query 文本查询（不含 tag: 语法）。
 * @param options 搜索选项（标签字段被忽略）。
 * @param highlightBackground 高亮背景色。
 * @param highlightForeground 高亮文字色。
 * @param textColor 普通文字色。
 */
QString buildSearchHighlightHtml(const QString& text, const QString& query,
                                 const SearchOptions& options,
                                 const QColor& highlightBackground,
                                 const QColor& highlightForeground,
                                 const QColor& textColor);

/** 侧栏文件夹全文搜索面板：异步搜索当前目录下的 Markdown / 文本文件。 */
class SearchPanel : public QWidget
{
    Q_OBJECT

public:
    explicit SearchPanel(QWidget* parent = nullptr);
    ~SearchPanel() override;

    /** 设置搜索根目录（绝对路径），并更新界面显示。 */
    void setRootPath(const QString& dir);
    /** 当前根目录绝对路径；未设置时为空。 */
    QString rootPath() const;
    /** 显示并聚焦搜索框、全选已有内容。 */
    void focusSearch();

    /**
     * 注入搜索历史文件路径并重新加载历史；传空串表示仅内存、不写盘。
     * 测试应注入临时路径，避免读写真实用户配置。
     */
    void setHistoryFilePath(const QString& filePath);
    /** 当前搜索历史文件路径；仅内存模式返回空串。 */
    QString historyFilePath() const;
    /** 返回最近搜索历史副本（最新在前，最多 10 条、已去重）。 */
    QStringList searchHistory() const;
    /** 记录一次搜索（去重、置顶、裁剪为 10 条并立即落盘）。 */
    void recordSearchHistory(const QString& query);
    /** 清空搜索历史、刷新历史菜单与补全器并落盘。 */
    void clearSearchHistory();

    /** 显式设置亮/暗主题（覆盖自动检测），用于主题切换后刷新高亮与委托绘制。 */
    void setDarkTheme(bool dark);
    /** 恢复按样式表/调色板自动检测主题。 */
    void clearDarkThemeOverride();
    /** 当前生效的是否为暗色主题。 */
    bool isDarkTheme() const;

signals:
    /** 激活某条命中；line 为 1 起始行号。 */
    void hitActivated(const QString& filePath, int line);
    /** 搜索状态提示（搜索中、结果数量、错误信息等）。 */
    void statusMessage(const QString& message);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void startSearch();
    void handleSearchFinished();
    void cancelPendingSearch(bool wait);
    void updateRootLabel();
    void setStatusText(const QString& text);
    void activateItem(QTreeWidgetItem* item);

    /** 从磁盘加载历史；损坏文件按空历史处理。 */
    void loadHistory();
    /** 原子写入历史 JSON；路径为空或失败时静默忽略。 */
    void saveHistory() const;
    /** 刷新历史下拉菜单与补全器模型。 */
    void rebuildHistoryUi();
    /** 弹出历史菜单。 */
    void showHistoryMenu();
    /** 自动检测暗色主题（解析应用样式表背景色，回退调色板亮度）。 */
    bool detectDarkTheme() const;

    QLabel* rootLabel_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QPushButton* historyButton_ = nullptr;
    QMenu* historyMenu_ = nullptr;
    QStringListModel* historyModel_ = nullptr;
    QLineEdit* tagEdit_ = nullptr;
    QComboBox* tagModeCombo_ = nullptr;
    QCheckBox* caseCheck_ = nullptr;
    QCheckBox* wholeWordCheck_ = nullptr;
    QCheckBox* regexCheck_ = nullptr;
    QTreeWidget* resultsTree_ = nullptr;
    QLabel* statusLabel_ = nullptr;

    QFutureWatcher<SearchResult>* watcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> cancelFlag_;
    quint64 requestId_ = 0;
    QString rootPath_;
    bool closing_ = false;

    /** 最近一次搜索实际使用的文本查询与选项（用于结果摘要高亮）。 */
    QString lastQuery_;
    SearchOptions lastOptions_;

    /** 搜索历史文件路径；空串表示仅内存。 */
    QString historyFilePath_;
    /** 最近搜索历史（最新在前，最多 10 条）。 */
    QStringList history_;

    /** 主题覆盖：-1 自动检测、0 亮色、1 暗色。 */
    int darkThemeOverride_ = -1;
    /** 自动检测结果缓存。 */
    mutable bool cachedAutoDark_ = false;
    mutable bool autoDarkCached_ = false;

    // 部分平台/样式下双击会同时触发 itemActivated 与 itemDoubleClicked，短时间去重
    QTreeWidgetItem* lastActivatedItem_ = nullptr;
    qint64 lastActivatedAtMs_ = 0;
};

} // namespace qingmo
