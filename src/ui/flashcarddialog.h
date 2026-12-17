// QingMo - 闪卡复习对话框（间隔重复）
#pragma once

#include "knowledge/flashcardstore.h"

#include <QColor>
#include <QDate>
#include <QDialog>
#include <QMap>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QVector>

class QComboBox;
class QEvent;
class QFrame;
class QKeyEvent;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace qingmo {

/**
 * 近 12 周（84 天）复习热力图控件。
 *
 * 12 列 × 7 行共 84 个 8px 圆角方格，颜色按当日复习次数映射为 0~4 级；
 * 最后一天为 endDate（默认为今天）。支持亮/暗两套配色、悬停 tooltip（日期 + 次数）
 * 与无障碍名称。
 */
class FlashcardHeatmapWidget : public QWidget
{
    Q_OBJECT

public:
    /** 构造空热力图（默认结束日期为今天）。 */
    explicit FlashcardHeatmapWidget(QWidget* parent = nullptr);

    /**
     * 设置复习日志与结束日期。
     * @param reviewLog 键为 yyyy-MM-dd 的每日统计。
     * @param endDate 最后一天；无效时使用当前日期。
     */
    void setData(const QMap<QString, DailyReviewStats>& reviewLog, const QDate& endDate);

    /** 设置亮/暗主题配色。 */
    void setDarkTheme(bool dark);
    /** 当前是否为暗色主题配色。 */
    bool isDarkTheme() const;

    /** 复习次数到热力图等级（0~4）的映射。 */
    static int levelForCount(int count);
    /** 指定日期对应的等级；超出 84 天范围返回 0。 */
    int levelForDate(const QDate& date) const;
    /** 指定日期对应的复习次数；超出范围返回 0。 */
    int countForDate(const QDate& date) const;
    /** 指定日期的 tooltip 文本（日期 + 次数）；超出范围返回空串。 */
    QString tooltipForDate(const QDate& date) const;
    /** 84 天中最旧的一天。 */
    QDate startDate() const;
    /** 最后一天（今天或注入日期）。 */
    QDate endDate() const;
    /** 84 天等级列表，按时间从旧到新排列。 */
    QVector<int> levels() const;

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;

private:
    /** 第 index 个方格（0 最旧，83 最新）的绘制矩形。 */
    QRect cellRect(int index) const;
    /** 根据控件坐标返回方格下标；未命中返回 -1。 */
    int cellIndexAt(const QPoint& pos) const;
    /** 第 index 个方格对应日期。 */
    QDate dateForIndex(int index) const;
    /** 等级颜色（亮/暗）。 */
    QColor colorForLevel(int level) const;

    /** 日期键 → 每日统计。 */
    QMap<QString, DailyReviewStats> m_log;
    /** 最后一天日期。 */
    QDate m_endDate;
    /** 是否使用暗色配色。 */
    bool m_dark = false;
};

/**
 * 闪卡复习对话框。
 *
 * 展示到期闪卡的问题，点击「显示答案」后展示答案并提供四档评分
 * （忘记/困难/一般/简单）；评分写入 FlashcardStore 并持久化，随后切换到下一张。
 * 快捷键：Space/Enter 显示答案，1/2/3/4 对应四档评分（答案显示后），Esc 关闭。
 *
 * 增强能力：
 * - 顶栏牌组选择器（全部/按标签/按文件夹/按文件），只复习当前牌组；
 * - 每日新卡/复习上限与“今日已完成”提示；达到上限的卡片不会被评分或消耗；
 * - 84 天复习热力图与今日统计；
 * - CSV 导入导出（可注入路径 API）与完成页操作按钮。
 *
 * 传入的 store 为 nullptr 时使用内部临时内存状态，不会写盘也不会崩溃。
 */
class FlashcardDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造复习对话框。
     * @param cards 全部候选闪卡；构造时会合并 store 中通过 CSV 导入持久化的卡片。
     * @param store 复习状态存储；可为 nullptr（使用内部临时内存状态）。
     * @param parent 父窗口。
     * @param fixedNowMs 测试用固定当前时间（epoch 毫秒）；< 0 使用系统时间。
     */
    explicit FlashcardDialog(const QVector<FlashcardItem>& cards,
                             FlashcardStore* store,
                             QWidget* parent = nullptr,
                             qint64 fixedNowMs = -1);
    ~FlashcardDialog() override = default;

    /** 重新过滤当前牌组到期闪卡（受每日上限约束）并显示第一张；无可用卡时显示完成页。 */
    void startReview();

    /** 返回本次开始复习后已评分的卡片数量。 */
    int reviewedCount() const;

    /** 返回当前牌组列表（含各牌组卡片总数）。 */
    QVector<FlashcardDeck> decks() const;
    /** 当前选中的牌组 ID（默认 "all"）。 */
    QString currentDeckId() const;
    /**
     * 切换当前牌组并重新开始本轮复习。
     * @return 牌组存在并切换成功返回 true；未知 ID 返回 false 且保持不变。
     */
    bool setDeck(const QString& deckId);

    /**
     * 更新每日新卡/复习上限并持久化；非复习状态下立即重新筛选队列。
     * 参数越界会被收敛到 [0, 9999]。
     */
    void setDailyLimits(int newLimit, int reviewLimit);

    /**
     * 从 CSV 文件导入卡片（默认跳过重复；可选 Overwrite 覆盖），合并并刷新牌组/队列，
     * 导入的新增/覆盖卡片写入 store 的 importedCards 并保存。
     * @param filePath CSV 文件路径。
     * @param policy 重复卡片处理策略。
     * @param error 失败时写入中文错误信息；成功但有行级错误时写入行级错误；完全成功清空。
     * @return 导入结果（ok=false 表示文件级失败，未修改任何状态）。
     */
    FlashcardCsvImportResult importCsvFromFile(const QString& filePath,
                                               CsvDuplicatePolicy policy = CsvDuplicatePolicy::Skip,
                                               QString* error = nullptr);

    /**
     * 将当前牌组卡片导出为 CSV 文件（UTF-8 BOM + RFC4180）。
     * @param filePath 目标路径。
     * @param error 失败时写入错误信息；成功清空。
     */
    bool exportCsvToFile(const QString& filePath, QString* error = nullptr) const;

    /** 显式设置亮/暗主题（覆盖自动检测），用于热力图配色。 */
    void setDarkTheme(bool dark);

    /** 当前生效时间戳（固定测试时间或系统时间）。 */
    qint64 currentTimeMs() const;

signals:
    /** 记录评分/导入等操作后发出，内容为中文状态提示。 */
    void statusMessage(const QString& message);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    /** 构建界面控件与布局。 */
    void buildUi();
    /** 显示当前卡的答案、启用评分按钮并滚动到答案可见。 */
    void showAnswer();
    /** 记录当前卡评分并切换到下一张或完成页。 */
    void grade(int grade);
    /** 将当前卡内容填充到界面并重置答案显示状态。 */
    void showCurrentCard();
    /** 切换到「今日复习完成」页面并按需显示上限提示。 */
    void showFinished();
    /** 刷新顶部「待复习 N 张」进度标签与进度条。 */
    void updateProgress();
    /** 刷新今日统计标签与热力图。 */
    void updateDailyStats();
    /** 重建牌组选择器（尽量保持当前牌组）。 */
    void rebuildDecks();
    /** 同步每日上限下拉框到 store 当前值。 */
    void syncLimitSelectors();
    /** 刷新热力图（数据、日期与主题）。 */
    void updateHeatmap();
    /** 检测当前是否暗色主题（解析样式表背景色，回退调色板亮度）。 */
    bool detectDarkTheme() const;
    /** 将答案标签滚动到视口顶部（夹紧范围），保证长问题下答案可见。 */
    void ensureAnswerVisible();
    /** 当前牌组标题。 */
    QString currentDeckTitle() const;
    /** 处理键盘按键；已处理返回 true。 */
    bool handleKey(QKeyEvent* event);
    /** 当前是否处于复习进行态。 */
    bool isReviewing() const;
    /** 当日新卡或复习额度是否已经用尽。 */
    bool dailyQuotaExhausted() const;
    /** 导入/导出按钮的交互槽。 */
    void onImportCsvClicked();
    void onExportCsvClicked();
    /** 完成页按钮槽。 */
    void onResetTodayClicked();

    /** 全部候选闪卡（含合并后的导入卡）。 */
    QVector<FlashcardItem> m_cards;
    /** 本次复习的到期卡队列（受牌组与每日上限过滤，保持输入顺序）。 */
    QVector<FlashcardItem> m_pendingCards;
    /** store 为空时使用的临时内存状态。 */
    FlashcardStore m_memoryStore;
    /** 实际使用的状态存储，始终非空。 */
    FlashcardStore* m_store = nullptr;
    /** 测试用固定当前时间；< 0 使用系统时间。 */
    qint64 m_fixedNowMs = -1;
    /** 当前牌组 ID。 */
    QString m_currentDeckId = QStringLiteral("all");
    /** 当前牌组缓存。 */
    QVector<FlashcardDeck> m_decks;
    /** 程序化更新牌组选择器时抑制信号。 */
    bool m_updatingDecks = false;
    /** 程序化更新上限选择器时抑制信号。 */
    bool m_updatingLimits = false;
    /** 是否存在因每日上限被跳过的到期卡。 */
    bool m_limitReached = false;
    /** 主题覆盖：-1 自动、0 亮、1 暗。 */
    int m_darkOverride = -1;

    /** 当前复习卡在 m_pendingCards 中的下标。 */
    int m_currentIndex = 0;
    /** 本次已复习数量。 */
    int m_reviewedCount = 0;
    /** 当前卡是否已显示答案。 */
    bool m_answerShown = false;

    QLabel* m_progressLabel = nullptr;
    QProgressBar* m_progressBar = nullptr;
    QLabel* m_dailyStatsLabel = nullptr;
    QLabel* m_questionLabel = nullptr;
    QLabel* m_answerLabel = nullptr;
    QLabel* m_finishedLabel = nullptr;
    QLabel* m_finishedHintLabel = nullptr;
    QComboBox* m_deckSelector = nullptr;
    QComboBox* m_newLimitSelector = nullptr;
    QComboBox* m_reviewLimitSelector = nullptr;
    QPushButton* m_importCsvButton = nullptr;
    QPushButton* m_exportCsvButton = nullptr;
    QPushButton* m_showAnswerButton = nullptr;
    QPushButton* m_againButton = nullptr;
    QPushButton* m_hardButton = nullptr;
    QPushButton* m_goodButton = nullptr;
    QPushButton* m_easyButton = nullptr;
    QPushButton* m_returnButton = nullptr;
    QPushButton* m_restartButton = nullptr;
    QPushButton* m_resetTodayButton = nullptr;
    FlashcardHeatmapWidget* m_heatmap = nullptr;
    QStackedWidget* m_stack = nullptr;
    QWidget* m_reviewPage = nullptr;
    QWidget* m_finishedPage = nullptr;
    QFrame* m_cardFrame = nullptr;
    QScrollArea* m_cardScroll = nullptr;
    QWidget* m_cardContent = nullptr;
};

} // namespace qingmo
