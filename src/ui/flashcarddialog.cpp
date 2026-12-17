// QingMo - 闪卡复习对话框实现
#include "ui/flashcarddialog.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <cmath>

namespace qingmo {

namespace {

/** 热力图显示天数。 */
constexpr int kHeatmapDays = 84;
/** 热力图行数（7 天/周，12 列 × 7 行 = 84 格）。 */
constexpr int kHeatmapRows = 7;
/** 热力图单格边长（像素）。 */
constexpr int kHeatmapCell = 8;
/** 热力图格间距（像素）。 */
constexpr int kHeatmapGap = 3;
/** 热力图内边距（像素）。 */
constexpr int kHeatmapPad = 1;

/** 每日上限下拉框预设值。 */
QList<int> limitPresets()
{
    return {0, 5, 10, 20, 50, 100, 200, 500};
}

/** 填充每日上限下拉框并选中当前值（不在预设时动态追加）。 */
void populateLimitSelector(QComboBox* combo, int value)
{
    if (!combo) {
        return;
    }
    const bool wasBlocked = combo->blockSignals(true);
    combo->clear();
    for (int preset : limitPresets()) {
        combo->addItem(QString::number(preset), preset);
    }
    int index = combo->findData(value);
    if (index < 0) {
        combo->addItem(QString::number(value), value);
        index = combo->count() - 1;
    }
    combo->setCurrentIndex(index);
    combo->blockSignals(wasBlocked);
}

/** 将牌组标题净化为可用作文件名的文本。 */
QString sanitizeCsvFileName(const QString& raw)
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
    if (result.isEmpty()) {
        result = QStringLiteral("flashcards");
    }
    return result.left(80);
}

} // namespace

// ---- FlashcardHeatmapWidget ----

FlashcardHeatmapWidget::FlashcardHeatmapWidget(QWidget* parent)
    : QWidget(parent)
    , m_endDate(QDate::currentDate())
{
    setObjectName(QStringLiteral("FlashcardHeatmap"));
    setAccessibleName(QStringLiteral("近 12 周复习热力图"));
    setAccessibleDescription(QStringLiteral("最近 84 天每日复习次数，颜色越深复习次数越多"));
    setToolTip(QStringLiteral("最近 12 周每日复习次数"));
    setMouseTracking(true);
    setFixedSize(132, 77);
}

void FlashcardHeatmapWidget::setData(const QMap<QString, DailyReviewStats>& reviewLog,
                                     const QDate& endDate)
{
    m_log = reviewLog;
    m_endDate = endDate.isValid() ? endDate : QDate::currentDate();
    update();
}

void FlashcardHeatmapWidget::setDarkTheme(bool dark)
{
    m_dark = dark;
    update();
}

bool FlashcardHeatmapWidget::isDarkTheme() const
{
    return m_dark;
}

int FlashcardHeatmapWidget::levelForCount(int count)
{
    return FlashcardStore::heatmapLevelForCount(count);
}

QDate FlashcardHeatmapWidget::endDate() const
{
    return m_endDate.isValid() ? m_endDate : QDate::currentDate();
}

QDate FlashcardHeatmapWidget::startDate() const
{
    return endDate().addDays(-(kHeatmapDays - 1));
}

QDate FlashcardHeatmapWidget::dateForIndex(int index) const
{
    return startDate().addDays(qBound(0, index, kHeatmapDays - 1));
}

int FlashcardHeatmapWidget::countForDate(const QDate& date) const
{
    if (!date.isValid() || date < startDate() || date > endDate()) {
        return 0;
    }
    return m_log.value(date.toString(Qt::ISODate)).reviews;
}

int FlashcardHeatmapWidget::levelForDate(const QDate& date) const
{
    if (!date.isValid() || date < startDate() || date > endDate()) {
        return 0;
    }
    return levelForCount(countForDate(date));
}

QString FlashcardHeatmapWidget::tooltipForDate(const QDate& date) const
{
    if (!date.isValid() || date < startDate() || date > endDate()) {
        return QString();
    }
    const QString dateStr = date.toString(Qt::ISODate);
    const DailyReviewStats stats = m_log.value(dateStr);
    if (stats.reviews <= 0) {
        return QStringLiteral("%1 · 复习 0 次").arg(dateStr);
    }
    return QStringLiteral("%1 · 复习 %2 次（新卡 %3 · 忘 %4 / 难 %5 / 一 %6 / 易 %7）")
        .arg(dateStr)
        .arg(stats.reviews)
        .arg(stats.newCards)
        .arg(stats.again)
        .arg(stats.hard)
        .arg(stats.good)
        .arg(stats.easy);
}

QVector<int> FlashcardHeatmapWidget::levels() const
{
    QVector<int> result;
    result.reserve(kHeatmapDays);
    for (int i = 0; i < kHeatmapDays; ++i) {
        result.append(levelForDate(dateForIndex(i)));
    }
    return result;
}

QSize FlashcardHeatmapWidget::sizeHint() const
{
    return QSize(132, 77);
}

QRect FlashcardHeatmapWidget::cellRect(int index) const
{
    const int col = index / kHeatmapRows;
    const int row = index % kHeatmapRows;
    return QRect(kHeatmapPad + col * (kHeatmapCell + kHeatmapGap),
                 kHeatmapPad + row * (kHeatmapCell + kHeatmapGap),
                 kHeatmapCell,
                 kHeatmapCell);
}

int FlashcardHeatmapWidget::cellIndexAt(const QPoint& pos) const
{
    for (int i = 0; i < kHeatmapDays; ++i) {
        if (cellRect(i).contains(pos)) {
            return i;
        }
    }
    return -1;
}

QColor FlashcardHeatmapWidget::colorForLevel(int level) const
{
    static const char* kLight[] = {"#E9EDF2", "#BFE3DB", "#7FC7B8", "#3FA391", "#1B7A69"};
    static const char* kDark[] = {"#2A2F36", "#234E54", "#2F8F86", "#49C2B0", "#7FE3D0"};
    const int clamped = qBound(0, level, 4);
    return QColor(QString::fromLatin1(m_dark ? kDark[clamped] : kLight[clamped]));
}

void FlashcardHeatmapWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    for (int i = 0; i < kHeatmapDays; ++i) {
        const int level = levelForDate(dateForIndex(i));
        painter.setBrush(colorForLevel(level));
        painter.drawRoundedRect(cellRect(i), 2.0, 2.0);
    }
}

bool FlashcardHeatmapWidget::event(QEvent* event)
{
    if (event && event->type() == QEvent::ToolTip) {
        auto* helpEvent = static_cast<QHelpEvent*>(event);
        const int index = cellIndexAt(helpEvent->pos());
        if (index >= 0) {
            const QString tip = tooltipForDate(dateForIndex(index));
            if (!tip.isEmpty()) {
                QToolTip::showText(helpEvent->globalPos(), tip, this);
            }
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QWidget::event(event);
}

// ---- FlashcardDialog ----

FlashcardDialog::FlashcardDialog(const QVector<FlashcardItem>& cards,
                                 FlashcardStore* store,
                                 QWidget* parent,
                                 qint64 fixedNowMs)
    : QDialog(parent)
    , m_cards(cards)
    , m_memoryStore(QString())
    , m_store(store ? store : &m_memoryStore)
    , m_fixedNowMs(fixedNowMs)
{
    if (m_store) {
        m_cards = FlashcardStore::mergeImportedCards(m_cards, m_store->importedCards());
    }
    buildUi();
    if (m_heatmap) {
        m_heatmap->setDarkTheme(detectDarkTheme());
    }
    syncLimitSelectors();
    rebuildDecks();
    startReview();
}

qint64 FlashcardDialog::currentTimeMs() const
{
    return m_fixedNowMs >= 0 ? m_fixedNowMs : QDateTime::currentMSecsSinceEpoch();
}

void FlashcardDialog::buildUi()
{
    setObjectName(QStringLiteral("FlashcardDialog"));
    setWindowTitle(QStringLiteral("闪卡复习"));
    setAccessibleName(QStringLiteral("闪卡复习"));
    setFixedSize(620, 460);
    setSizeGripEnabled(false);
    setFocusPolicy(Qt::StrongFocus);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(20, 16, 20, 16);
    rootLayout->setSpacing(10);

    // 顶栏：左侧为牌组/CSV/上限/统计/进度，右侧为 84 天热力图
    auto* headerLayout = new QHBoxLayout();
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(12);
    auto* headerLeft = new QVBoxLayout();
    headerLeft->setContentsMargins(0, 0, 0, 0);
    headerLeft->setSpacing(6);

    auto* deckRow = new QHBoxLayout();
    deckRow->setContentsMargins(0, 0, 0, 0);
    deckRow->setSpacing(6);
    auto* deckLabel = new QLabel(QStringLiteral("牌组"), this);
    deckLabel->setProperty("subtitle", true);
    m_deckSelector = new QComboBox(this);
    m_deckSelector->setObjectName(QStringLiteral("FlashcardDeckSelector"));
    m_deckSelector->setAccessibleName(QStringLiteral("选择牌组"));
    m_deckSelector->setToolTip(QStringLiteral("只复习所选牌组；括号内为该牌组卡片总数"));
    m_deckSelector->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_deckSelector->setMinimumWidth(140);
    m_importCsvButton = new QPushButton(QStringLiteral("导入 CSV…"), this);
    m_importCsvButton->setObjectName(QStringLiteral("FlashcardImportCsvButton"));
    m_importCsvButton->setAccessibleName(QStringLiteral("导入闪卡 CSV"));
    m_importCsvButton->setToolTip(QStringLiteral("从 CSV 文件导入闪卡（支持引号、多行字段与重复处理）"));
    m_importCsvButton->setAutoDefault(false);
    m_exportCsvButton = new QPushButton(QStringLiteral("导出 CSV…"), this);
    m_exportCsvButton->setObjectName(QStringLiteral("FlashcardExportCsvButton"));
    m_exportCsvButton->setAccessibleName(QStringLiteral("导出当前牌组 CSV"));
    m_exportCsvButton->setToolTip(QStringLiteral("将当前牌组卡片导出为 UTF-8 CSV"));
    m_exportCsvButton->setAutoDefault(false);
    deckRow->addWidget(deckLabel);
    deckRow->addWidget(m_deckSelector, 1);
    deckRow->addWidget(m_importCsvButton);
    deckRow->addWidget(m_exportCsvButton);
    headerLeft->addLayout(deckRow);

    auto* limitsRow = new QHBoxLayout();
    limitsRow->setContentsMargins(0, 0, 0, 0);
    limitsRow->setSpacing(6);
    auto* newLimitLabel = new QLabel(QStringLiteral("新卡"), this);
    newLimitLabel->setProperty("subtitle", true);
    m_newLimitSelector = new QComboBox(this);
    m_newLimitSelector->setObjectName(QStringLiteral("FlashcardNewLimitSelector"));
    m_newLimitSelector->setAccessibleName(QStringLiteral("每日新卡上限"));
    m_newLimitSelector->setToolTip(QStringLiteral("每日最多学习的新卡片数量（0 表示今日暂停新卡）"));
    m_newLimitSelector->setFixedWidth(64);
    auto* reviewLimitLabel = new QLabel(QStringLiteral("复习"), this);
    reviewLimitLabel->setProperty("subtitle", true);
    m_reviewLimitSelector = new QComboBox(this);
    m_reviewLimitSelector->setObjectName(QStringLiteral("FlashcardReviewLimitSelector"));
    m_reviewLimitSelector->setAccessibleName(QStringLiteral("每日复习上限"));
    m_reviewLimitSelector->setToolTip(QStringLiteral("每日最多复习的已有卡片数量（0 表示今日暂停复习）"));
    m_reviewLimitSelector->setFixedWidth(64);
    limitsRow->addWidget(newLimitLabel);
    limitsRow->addWidget(m_newLimitSelector);
    limitsRow->addWidget(reviewLimitLabel);
    limitsRow->addWidget(m_reviewLimitSelector);
    limitsRow->addStretch(1);
    headerLeft->addLayout(limitsRow);

    auto* progressRow = new QHBoxLayout();
    progressRow->setContentsMargins(0, 0, 0, 0);
    progressRow->setSpacing(8);
    m_progressLabel = new QLabel(this);
    m_progressLabel->setObjectName(QStringLiteral("FlashcardProgressLabel"));
    m_progressLabel->setAccessibleName(QStringLiteral("待复习数量"));
    QFont progressFont = m_progressLabel->font();
    progressFont.setBold(true);
    m_progressLabel->setFont(progressFont);
    m_progressBar = new QProgressBar(this);
    m_progressBar->setTextVisible(false);
    m_progressBar->setFixedHeight(6);
    m_progressBar->setMinimum(0);
    m_progressBar->setMaximum(1);
    m_progressBar->setValue(0);
    m_progressBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    progressRow->addWidget(m_progressLabel);
    progressRow->addWidget(m_progressBar, 1);
    headerLeft->addLayout(progressRow);

    m_dailyStatsLabel = new QLabel(this);
    m_dailyStatsLabel->setObjectName(QStringLiteral("FlashcardDailyStatsLabel"));
    m_dailyStatsLabel->setAccessibleName(QStringLiteral("今日复习统计"));
    m_dailyStatsLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    QFont statsFont = m_dailyStatsLabel->font();
    statsFont.setPointSize(9);
    m_dailyStatsLabel->setFont(statsFont);
    headerLeft->addWidget(m_dailyStatsLabel);

    headerLayout->addLayout(headerLeft, 1);
    m_heatmap = new FlashcardHeatmapWidget(this);
    headerLayout->addWidget(m_heatmap, 0, Qt::AlignTop);
    rootLayout->addLayout(headerLayout);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("FlashcardStack"));
    rootLayout->addWidget(m_stack, 1);

    // 复习页：问题/答案卡片 + 显示答案按钮 + 四档评分按钮
    m_reviewPage = new QWidget(m_stack);
    m_reviewPage->setObjectName(QStringLiteral("FlashcardReviewPage"));
    auto* reviewLayout = new QVBoxLayout(m_reviewPage);
    reviewLayout->setContentsMargins(0, 0, 0, 0);
    reviewLayout->setSpacing(12);

    m_cardFrame = new QFrame(m_reviewPage);
    m_cardFrame->setObjectName(QStringLiteral("FlashcardCardFrame"));
    m_cardFrame->setFrameShape(QFrame::StyledPanel);
    auto* cardLayout = new QVBoxLayout(m_cardFrame);
    cardLayout->setContentsMargins(24, 20, 24, 20);
    cardLayout->setSpacing(12);

    // 问题/答案放入可滚动容器：超长文本自动换行并可按需滚动完整阅读，避免被固定高度裁切。
    m_cardScroll = new QScrollArea(m_cardFrame);
    m_cardScroll->setObjectName(QStringLiteral("FlashcardCardScroll"));
    m_cardScroll->setFrameShape(QFrame::NoFrame);
    m_cardScroll->setWidgetResizable(true);
    m_cardScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_cardScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_cardScroll->setFocusPolicy(Qt::NoFocus);
    m_cardScroll->viewport()->setAutoFillBackground(false);

    m_cardContent = new QWidget(m_cardScroll);
    m_cardContent->setObjectName(QStringLiteral("FlashcardCardContent"));
    m_cardContent->setAutoFillBackground(false);
    auto* contentLayout = new QVBoxLayout(m_cardContent);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(12);

    m_questionLabel = new QLabel(m_cardContent);
    m_questionLabel->setObjectName(QStringLiteral("FlashcardQuestionLabel"));
    m_questionLabel->setAccessibleName(QStringLiteral("闪卡问题"));
    m_questionLabel->setTextFormat(Qt::PlainText);
    m_questionLabel->setWordWrap(true);
    m_questionLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_questionLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_questionLabel->setCursor(Qt::PointingHandCursor);
    QFont questionFont = m_questionLabel->font();
    questionFont.setPointSize(18);
    questionFont.setBold(true);
    m_questionLabel->setFont(questionFont);
    contentLayout->addWidget(m_questionLabel);

    m_answerLabel = new QLabel(m_cardContent);
    m_answerLabel->setObjectName(QStringLiteral("FlashcardAnswerLabel"));
    m_answerLabel->setAccessibleName(QStringLiteral("闪卡答案"));
    m_answerLabel->setTextFormat(Qt::PlainText);
    m_answerLabel->setWordWrap(true);
    m_answerLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_answerLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    QFont answerFont = m_answerLabel->font();
    answerFont.setPointSize(14);
    m_answerLabel->setFont(answerFont);
    m_answerLabel->setVisible(false);
    contentLayout->addWidget(m_answerLabel);
    contentLayout->addStretch(1);

    m_cardScroll->setWidget(m_cardContent);
    cardLayout->addWidget(m_cardScroll, 1);

    reviewLayout->addWidget(m_cardFrame, 1);

    m_showAnswerButton = new QPushButton(QStringLiteral("显示答案"), m_reviewPage);
    m_showAnswerButton->setObjectName(QStringLiteral("FlashcardShowAnswerButton"));
    m_showAnswerButton->setAccessibleName(QStringLiteral("显示答案"));
    m_showAnswerButton->setFocusPolicy(Qt::NoFocus);
    m_showAnswerButton->setAutoDefault(false);
    m_showAnswerButton->setMinimumHeight(40);
    m_showAnswerButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_showAnswerButton->setToolTip(QStringLiteral("空格 / 回车"));
    connect(m_showAnswerButton, &QPushButton::clicked, this, &FlashcardDialog::showAnswer);
    reviewLayout->addWidget(m_showAnswerButton);

    auto* gradeLayout = new QHBoxLayout();
    gradeLayout->setSpacing(10);

    auto makeGradeButton = [this](const QString& text,
                                  const QString& objectName,
                                  const QString& gradeRole,
                                  const QString& shortcutTip) {
        auto* button = new QPushButton(text, m_reviewPage);
        button->setObjectName(objectName);
        button->setAccessibleName(text);
        button->setProperty("grade", gradeRole);
        button->setFocusPolicy(Qt::NoFocus);
        button->setAutoDefault(false);
        button->setMinimumHeight(40);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setToolTip(shortcutTip);
        return button;
    };

    m_againButton = makeGradeButton(QStringLiteral("忘记"),
                                    QStringLiteral("FlashcardAgainButton"),
                                    QStringLiteral("again"),
                                    QStringLiteral("快捷键 1"));
    m_hardButton = makeGradeButton(QStringLiteral("困难"),
                                   QStringLiteral("FlashcardHardButton"),
                                   QStringLiteral("hard"),
                                   QStringLiteral("快捷键 2"));
    m_goodButton = makeGradeButton(QStringLiteral("一般"),
                                   QStringLiteral("FlashcardGoodButton"),
                                   QStringLiteral("good"),
                                   QStringLiteral("快捷键 3"));
    m_easyButton = makeGradeButton(QStringLiteral("简单"),
                                   QStringLiteral("FlashcardEasyButton"),
                                   QStringLiteral("easy"),
                                   QStringLiteral("快捷键 4"));

    gradeLayout->addWidget(m_againButton);
    gradeLayout->addWidget(m_hardButton);
    gradeLayout->addWidget(m_goodButton);
    gradeLayout->addWidget(m_easyButton);
    reviewLayout->addLayout(gradeLayout);

    connect(m_againButton, &QPushButton::clicked, this, [this]() {
        grade(FlashcardStore::GradeAgain);
    });
    connect(m_hardButton, &QPushButton::clicked, this, [this]() {
        grade(FlashcardStore::GradeHard);
    });
    connect(m_goodButton, &QPushButton::clicked, this, [this]() {
        grade(FlashcardStore::GradeGood);
    });
    connect(m_easyButton, &QPushButton::clicked, this, [this]() {
        grade(FlashcardStore::GradeEasy);
    });

    // 完成页
    m_finishedPage = new QWidget(m_stack);
    m_finishedPage->setObjectName(QStringLiteral("FlashcardFinishedPage"));
    auto* finishedLayout = new QVBoxLayout(m_finishedPage);
    finishedLayout->setContentsMargins(0, 0, 0, 0);
    finishedLayout->setSpacing(10);
    finishedLayout->addStretch(1);

    m_finishedLabel = new QLabel(QStringLiteral("今日复习完成"), m_finishedPage);
    m_finishedLabel->setObjectName(QStringLiteral("FlashcardFinishedLabel"));
    m_finishedLabel->setAccessibleName(QStringLiteral("今日复习完成"));
    m_finishedLabel->setTextFormat(Qt::PlainText);
    m_finishedLabel->setWordWrap(true);
    m_finishedLabel->setAlignment(Qt::AlignCenter);
    QFont finishedFont = m_finishedLabel->font();
    finishedFont.setPointSize(20);
    finishedFont.setBold(true);
    m_finishedLabel->setFont(finishedFont);
    finishedLayout->addWidget(m_finishedLabel);

    m_finishedHintLabel = new QLabel(QStringLiteral("本轮到期闪卡已全部复习完毕"), m_finishedPage);
    m_finishedHintLabel->setObjectName(QStringLiteral("FlashcardFinishedHintLabel"));
    m_finishedHintLabel->setProperty("subtitle", true);
    m_finishedHintLabel->setAlignment(Qt::AlignCenter);
    m_finishedHintLabel->setWordWrap(true);
    finishedLayout->addWidget(m_finishedHintLabel);

    auto* finishedButtons = new QHBoxLayout();
    finishedButtons->setContentsMargins(0, 0, 0, 0);
    finishedButtons->setSpacing(10);
    finishedButtons->addStretch(1);
    m_returnButton = new QPushButton(QStringLiteral("返回"), m_finishedPage);
    m_returnButton->setObjectName(QStringLiteral("FlashcardReturnButton"));
    m_returnButton->setAccessibleName(QStringLiteral("返回"));
    m_returnButton->setToolTip(QStringLiteral("关闭闪卡复习窗口"));
    m_returnButton->setAutoDefault(false);
    m_returnButton->setMinimumHeight(34);
    m_restartButton = new QPushButton(QStringLiteral("重新开始"), m_finishedPage);
    m_restartButton->setObjectName(QStringLiteral("FlashcardRestartButton"));
    m_restartButton->setAccessibleName(QStringLiteral("重新开始本轮复习"));
    m_restartButton->setToolTip(QStringLiteral("按当前牌组与每日上限重新筛选到期卡片"));
    m_restartButton->setAutoDefault(false);
    m_restartButton->setMinimumHeight(34);
    m_resetTodayButton = new QPushButton(QStringLiteral("重置今日"), m_finishedPage);
    m_resetTodayButton->setObjectName(QStringLiteral("FlashcardResetTodayButton"));
    m_resetTodayButton->setAccessibleName(QStringLiteral("重置今日复习统计"));
    m_resetTodayButton->setToolTip(QStringLiteral("清空今日复习次数与上限占用（不改变卡片到期时间）"));
    m_resetTodayButton->setAutoDefault(false);
    m_resetTodayButton->setMinimumHeight(34);
    finishedButtons->addWidget(m_returnButton);
    finishedButtons->addWidget(m_restartButton);
    finishedButtons->addWidget(m_resetTodayButton);
    finishedButtons->addStretch(1);
    finishedLayout->addSpacing(2);
    finishedLayout->addLayout(finishedButtons);
    finishedLayout->addStretch(2);

    connect(m_returnButton, &QPushButton::clicked, this, [this]() { reject(); });
    connect(m_restartButton, &QPushButton::clicked, this, &FlashcardDialog::startReview);
    connect(m_resetTodayButton, &QPushButton::clicked, this, &FlashcardDialog::onResetTodayClicked);

    m_stack->addWidget(m_reviewPage);
    m_stack->addWidget(m_finishedPage);

    // 顶栏交互
    connect(m_deckSelector,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            [this](int index) {
                if (m_updatingDecks || index < 0) {
                    return;
                }
                const QString deckId = m_deckSelector->itemData(index).toString();
                if (deckId != m_currentDeckId) {
                    setDeck(deckId);
                }
            });
    const auto onLimitChanged = [this]() {
        if (m_updatingLimits) {
            return;
        }
        const int newLimit = m_newLimitSelector->currentData().toInt();
        const int reviewLimit = m_reviewLimitSelector->currentData().toInt();
        if (newLimit == m_store->dailyNewLimit() && reviewLimit == m_store->dailyReviewLimit()) {
            return;
        }
        setDailyLimits(newLimit, reviewLimit);
    };
    connect(m_newLimitSelector,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            [onLimitChanged](int) { onLimitChanged(); });
    connect(m_reviewLimitSelector,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            [onLimitChanged](int) { onLimitChanged(); });
    connect(m_importCsvButton, &QPushButton::clicked, this, &FlashcardDialog::onImportCsvClicked);
    connect(m_exportCsvButton, &QPushButton::clicked, this, &FlashcardDialog::onExportCsvClicked);

    // 键盘快捷键：在子控件上安装事件过滤器，避免焦点停在被点击的控件上丢失按键。
    auto watchKeys = [this](QWidget* widget) {
        if (widget) {
            widget->installEventFilter(this);
        }
    };
    watchKeys(m_questionLabel);
    watchKeys(m_answerLabel);
    watchKeys(m_cardContent);
    watchKeys(m_cardScroll);
    watchKeys(m_cardFrame);
    watchKeys(m_reviewPage);
    watchKeys(m_finishedPage);
    watchKeys(m_showAnswerButton);
    watchKeys(m_againButton);
    watchKeys(m_hardButton);
    watchKeys(m_goodButton);
    watchKeys(m_easyButton);
}

void FlashcardDialog::startReview()
{
    m_reviewedCount = 0;
    m_answerShown = false;
    m_currentIndex = 0;
    m_limitReached = false;

    const qint64 nowMs = currentTimeMs();
    const DailyReviewStats todayStats = m_store->dailyStatsFor(nowMs);
    int remainingNew = qMax(0, m_store->dailyNewLimit() - todayStats.newCards);
    int remainingReview = qMax(0, m_store->dailyReviewLimit() - todayStats.reviewCards());

    const QVector<FlashcardItem> deckCards =
        FlashcardStore::filterByDeck(m_cards, m_currentDeckId);
    const QVector<FlashcardItem> due = m_store->dueItems(deckCards, nowMs);
    QVector<FlashcardItem> pending;
    pending.reserve(due.size());
    for (const FlashcardItem& item : due) {
        const FlashcardState state = m_store->stateFor(item.id);
        const bool isNew = state.reviews <= 0;
        if (isNew) {
            if (remainingNew > 0) {
                pending.append(item);
                --remainingNew;
            } else {
                m_limitReached = true;
            }
        } else {
            if (remainingReview > 0) {
                pending.append(item);
                --remainingReview;
            } else {
                m_limitReached = true;
            }
        }
    }
    m_pendingCards = pending;

    if (m_pendingCards.isEmpty()) {
        showFinished();
    } else {
        m_stack->setCurrentWidget(m_reviewPage);
        showCurrentCard();
    }
    if (isVisible()) {
        setFocus();
    }
}

int FlashcardDialog::reviewedCount() const
{
    return m_reviewedCount;
}

QVector<FlashcardDeck> FlashcardDialog::decks() const
{
    return m_decks;
}

QString FlashcardDialog::currentDeckId() const
{
    return m_currentDeckId;
}

bool FlashcardDialog::setDeck(const QString& deckId)
{
    bool exists = false;
    for (const FlashcardDeck& deck : m_decks) {
        if (deck.id == deckId) {
            exists = true;
            break;
        }
    }
    if (!exists) {
        return false;
    }
    m_currentDeckId = deckId;
    if (m_deckSelector) {
        const int index = m_deckSelector->findData(deckId);
        if (index >= 0) {
            const bool wasBlocked = m_deckSelector->blockSignals(true);
            m_deckSelector->setCurrentIndex(index);
            m_deckSelector->blockSignals(wasBlocked);
        }
    }
    startReview();
    return true;
}

void FlashcardDialog::setDailyLimits(int newLimit, int reviewLimit)
{
    m_store->setDailyLimits(newLimit, reviewLimit);
    m_store->save();
    syncLimitSelectors();
    if (!isReviewing()) {
        startReview();
    } else {
        updateProgress();
    }
}

FlashcardCsvImportResult FlashcardDialog::importCsvFromFile(const QString& filePath,
                                                           CsvDuplicatePolicy policy,
                                                           QString* error)
{
    FlashcardCsvImportResult result = FlashcardStore::importCsvFile(filePath, m_cards, policy);
    if (!result.ok) {
        const QString message = result.error.isEmpty() ? QStringLiteral("导入 CSV 失败") : result.error;
        if (error) {
            *error = message;
        }
        emit statusMessage(message);
        return result;
    }

    m_cards = result.mergedCards;

    // 持久化本次新增/覆盖的卡片，供下次打开对话框时合并显示
    QVector<FlashcardItem> imported = m_store->importedCards();
    for (const FlashcardItem& changed : result.changedCards) {
        bool replaced = false;
        for (int i = 0; i < imported.size(); ++i) {
            if (imported.at(i).id == changed.id) {
                imported[i] = changed;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            imported.append(changed);
        }
    }
    m_store->setImportedCards(imported);
    m_store->save();

    const bool wasReviewing = isReviewing();
    rebuildDecks();
    if (!wasReviewing) {
        startReview();
    } else {
        updateProgress();
    }

    const QString summary = QStringLiteral("已导入 %1 张闪卡，覆盖 %2 张，跳过重复 %3 行，无效行 %4 行")
                                .arg(result.imported)
                                .arg(result.overwritten)
                                .arg(result.skippedDuplicates)
                                .arg(result.invalidRows);
    const QString rowErrors = result.errors.join(QStringLiteral("；"));
    emit statusMessage(rowErrors.isEmpty() ? summary : summary + QStringLiteral("；") + rowErrors);
    if (error) {
        *error = rowErrors;
    }
    return result;
}

bool FlashcardDialog::exportCsvToFile(const QString& filePath, QString* error) const
{
    const QVector<FlashcardItem> cards =
        FlashcardStore::filterByDeck(m_cards, m_currentDeckId);
    return m_store->exportCsvToFile(filePath, cards, currentDeckTitle(), error);
}

void FlashcardDialog::setDarkTheme(bool dark)
{
    m_darkOverride = dark ? 1 : 0;
    updateHeatmap();
    update();
}

void FlashcardDialog::showAnswer()
{
    if (!isReviewing() || m_answerShown) {
        return;
    }
    m_answerShown = true;
    m_answerLabel->setVisible(true);
    if (m_cardContent && m_cardContent->layout()) {
        m_cardContent->layout()->activate();
    }
    m_showAnswerButton->setVisible(false);
    m_showAnswerButton->setEnabled(false);
    m_againButton->setEnabled(true);
    m_hardButton->setEnabled(true);
    m_goodButton->setEnabled(true);
    m_easyButton->setEnabled(true);
    ensureAnswerVisible();
    // 布局在下一轮事件循环稳定后再校准一次，确保长问题下答案顶部可见
    QTimer::singleShot(0, this, [this]() { ensureAnswerVisible(); });
}

void FlashcardDialog::grade(int grade)
{
    if (!isReviewing() || !m_answerShown) {
        return;
    }
    const FlashcardItem item = m_pendingCards.at(m_currentIndex);
    const qint64 nowMs = currentTimeMs();
    m_store->recordReview(item.id, grade, nowMs);
    m_store->save();
    m_reviewedCount += 1;

    QString gradeName;
    switch (grade) {
    case FlashcardStore::GradeAgain:
        gradeName = QStringLiteral("忘记");
        break;
    case FlashcardStore::GradeHard:
        gradeName = QStringLiteral("困难");
        break;
    case FlashcardStore::GradeGood:
        gradeName = QStringLiteral("一般");
        break;
    case FlashcardStore::GradeEasy:
        gradeName = QStringLiteral("简单");
        break;
    default:
        gradeName = QStringLiteral("一般");
        break;
    }
    emit statusMessage(QStringLiteral("已记录复习评分：%1").arg(gradeName));

    m_answerShown = false;
    m_currentIndex += 1;
    if (m_currentIndex >= m_pendingCards.size()) {
        showFinished();
    } else {
        showCurrentCard();
    }
}

void FlashcardDialog::showCurrentCard()
{
    m_answerShown = false;
    const FlashcardItem& item = m_pendingCards.at(m_currentIndex);
    m_questionLabel->setText(item.question);
    m_answerLabel->setText(item.answer);
    m_answerLabel->setVisible(false);
    if (m_cardScroll && m_cardScroll->verticalScrollBar()) {
        m_cardScroll->verticalScrollBar()->setValue(0);
    }
    m_showAnswerButton->setVisible(true);
    m_showAnswerButton->setEnabled(true);
    m_againButton->setEnabled(false);
    m_hardButton->setEnabled(false);
    m_goodButton->setEnabled(false);
    m_easyButton->setEnabled(false);
    m_stack->setCurrentWidget(m_reviewPage);
    updateProgress();
}

void FlashcardDialog::showFinished()
{
    m_currentIndex = m_pendingCards.size();
    m_answerShown = false;
    m_stack->setCurrentWidget(m_finishedPage);
    if (m_finishedHintLabel) {
        if (m_limitReached || dailyQuotaExhausted()) {
            m_finishedHintLabel->setText(
                QStringLiteral("今日已完成：已达到每日上限（新卡 %1 / 复习 %2），明天自动恢复额度")
                    .arg(m_store->dailyNewLimit())
                    .arg(m_store->dailyReviewLimit()));
        } else {
            m_finishedHintLabel->setText(QStringLiteral("本轮到期闪卡已全部复习完毕"));
        }
    }
    updateProgress();
}

void FlashcardDialog::updateProgress()
{
    const int remaining = qMax(0, m_pendingCards.size() - m_currentIndex);
    m_progressLabel->setText(QStringLiteral("待复习 %1 张").arg(remaining));
    if (m_progressBar) {
        const int total = m_pendingCards.size();
        m_progressBar->setVisible(total > 0);
        m_progressBar->setRange(0, qMax(1, total));
        m_progressBar->setValue(qBound(0, m_currentIndex, qMax(1, total)));
    }
    updateDailyStats();
}

void FlashcardDialog::updateDailyStats()
{
    if (!m_dailyStatsLabel || !m_store) {
        return;
    }
    const qint64 nowMs = currentTimeMs();
    const DailyReviewStats today = m_store->dailyStatsFor(nowMs);
    const int remainingNew = qMax(0, m_store->dailyNewLimit() - today.newCards);
    const int remainingDue = qMax(0, m_pendingCards.size() - m_currentIndex);
    QString text = QStringLiteral("今日已复习 %1 次 · 剩余新卡 %2 · 待复习 %3 张")
                       .arg(today.reviews)
                       .arg(remainingNew)
                       .arg(remainingDue);
    if ((m_limitReached || dailyQuotaExhausted()) && !isReviewing()) {
        text += QStringLiteral(" · 今日已完成");
    }
    m_dailyStatsLabel->setText(text);
    updateHeatmap();
}

void FlashcardDialog::updateHeatmap()
{
    if (!m_heatmap || !m_store) {
        return;
    }
    const qint64 nowMs = currentTimeMs();
    const QDate today = QDateTime::fromMSecsSinceEpoch(nowMs).date();
    m_heatmap->setDarkTheme(detectDarkTheme());
    m_heatmap->setData(m_store->reviewLog(), today);
}

void FlashcardDialog::ensureAnswerVisible()
{
    if (!m_cardScroll || !m_answerLabel || !m_answerLabel->isVisible() || !m_cardContent) {
        return;
    }
    if (m_cardContent->layout()) {
        m_cardContent->layout()->activate();
    }
    QScrollBar* bar = m_cardScroll->verticalScrollBar();
    if (!bar) {
        return;
    }
    const int answerY = m_answerLabel->mapTo(m_cardContent, QPoint(0, 0)).y();
    bar->setValue(qBound(0, answerY - 6, bar->maximum()));
}

bool FlashcardDialog::detectDarkTheme() const
{
    if (m_darkOverride == 0) {
        return false;
    }
    if (m_darkOverride == 1) {
        return true;
    }
    bool dark = palette().color(QPalette::Window).lightness() < 128;
    if (qApp) {
        const QString styleSheet = qApp->styleSheet();
        if (!styleSheet.isEmpty()) {
            static const QRegularExpression re(
                QStringLiteral("QDialog#FlashcardDialog\\s*\\{[^}]*background\\s*:\\s*(#[0-9a-fA-F]{6})"));
            const QRegularExpressionMatch match = re.match(styleSheet);
            if (match.hasMatch()) {
                const QColor bg(match.captured(1));
                if (bg.isValid()) {
                    dark = bg.lightness() < 128;
                }
            }
        }
    }
    return dark;
}

QString FlashcardDialog::currentDeckTitle() const
{
    for (const FlashcardDeck& deck : m_decks) {
        if (deck.id == m_currentDeckId) {
            return deck.title;
        }
    }
    return QStringLiteral("全部卡片");
}

void FlashcardDialog::rebuildDecks()
{
    const QString keepId = m_currentDeckId;
    m_decks = FlashcardStore::buildDecks(m_cards);
    bool found = false;
    for (const FlashcardDeck& deck : m_decks) {
        if (deck.id == keepId) {
            found = true;
            break;
        }
    }
    if (!found) {
        m_currentDeckId = QStringLiteral("all");
    }
    if (!m_deckSelector) {
        return;
    }
    m_updatingDecks = true;
    m_deckSelector->clear();
    int selectedIndex = 0;
    for (int i = 0; i < m_decks.size(); ++i) {
        const FlashcardDeck& deck = m_decks.at(i);
        m_deckSelector->addItem(QStringLiteral("%1 (%2)").arg(deck.title).arg(deck.cardCount),
                                deck.id);
        if (!deck.key.isEmpty()) {
            m_deckSelector->setItemData(i, deck.key, Qt::ToolTipRole);
        } else {
            m_deckSelector->setItemData(i, deck.title, Qt::ToolTipRole);
        }
        if (deck.id == m_currentDeckId) {
            selectedIndex = i;
        }
    }
    m_deckSelector->setCurrentIndex(selectedIndex);
    m_updatingDecks = false;
    updateDailyStats();
}

void FlashcardDialog::syncLimitSelectors()
{
    if (!m_newLimitSelector || !m_reviewLimitSelector || !m_store) {
        return;
    }
    m_updatingLimits = true;
    populateLimitSelector(m_newLimitSelector, m_store->dailyNewLimit());
    populateLimitSelector(m_reviewLimitSelector, m_store->dailyReviewLimit());
    m_updatingLimits = false;
}

void FlashcardDialog::onResetTodayClicked()
{
    const QString key = FlashcardStore::dateKey(currentTimeMs());
    m_store->resetDailyStats(key);
    m_store->save();
    emit statusMessage(QStringLiteral("已重置今日复习统计"));
    startReview();
}

void FlashcardDialog::onImportCsvClicked()
{
    QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (startDir.isEmpty()) {
        startDir = QDir::homePath();
    }
    const QString filePath = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("导入闪卡 CSV"),
        startDir,
        QStringLiteral("CSV 文件 (*.csv);;所有文件 (*)"));
    if (filePath.isEmpty()) {
        return;
    }

    QMessageBox box(QMessageBox::Question,
                    QStringLiteral("导入闪卡 CSV"),
                    QStringLiteral("遇到重复卡片（相同 ID 或相同问题与答案）时如何处理？"),
                    QMessageBox::NoButton,
                    this);
    QPushButton* skipButton = box.addButton(QStringLiteral("跳过重复（推荐）"), QMessageBox::AcceptRole);
    QPushButton* overwriteButton = box.addButton(QStringLiteral("覆盖已有"), QMessageBox::DestructiveRole);
    QPushButton* cancelButton = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(skipButton);
    box.setEscapeButton(cancelButton);
    box.exec();
    const QAbstractButton* clicked = box.clickedButton();
    if (!clicked || clicked == cancelButton) {
        return;
    }
    const CsvDuplicatePolicy policy = (clicked == overwriteButton) ? CsvDuplicatePolicy::Overwrite
                                                                   : CsvDuplicatePolicy::Skip;

    QString error;
    const FlashcardCsvImportResult result = importCsvFromFile(filePath, policy, &error);
    if (!result.ok) {
        QMessageBox::warning(this, QStringLiteral("导入失败"), error);
        return;
    }
    const QString summary = QStringLiteral("导入完成：新增 %1 张，覆盖 %2 张，跳过重复 %3 行，无效行 %4 行")
                                .arg(result.imported)
                                .arg(result.overwritten)
                                .arg(result.skippedDuplicates)
                                .arg(result.invalidRows);
    if (!error.isEmpty() || result.invalidRows > 0) {
        QMessageBox::warning(this,
                             QStringLiteral("导入完成（含问题行）"),
                             error.isEmpty() ? summary : summary + QStringLiteral("\n") + error);
    } else {
        QMessageBox::information(this, QStringLiteral("导入完成"), summary);
    }
}

void FlashcardDialog::onExportCsvClicked()
{
    QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (startDir.isEmpty()) {
        startDir = QDir::homePath();
    }
    const QString suggested = QDir(startDir).filePath(
        sanitizeCsvFileName(currentDeckTitle()) + QStringLiteral(".csv"));
    QString filePath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出闪卡 CSV"),
        suggested,
        QStringLiteral("CSV 文件 (*.csv);;所有文件 (*)"));
    if (filePath.isEmpty()) {
        return;
    }
    if (QFileInfo(filePath).suffix().isEmpty()) {
        filePath += QStringLiteral(".csv");
    }
    QString error;
    if (!exportCsvToFile(filePath, &error)) {
        QMessageBox::warning(this,
                             QStringLiteral("导出失败"),
                             error.isEmpty() ? QStringLiteral("导出 CSV 失败") : error);
        return;
    }
    const QVector<FlashcardItem> cards =
        FlashcardStore::filterByDeck(m_cards, m_currentDeckId);
    const QString message = QStringLiteral("已导出 %1 张闪卡到 %2")
                                .arg(cards.size())
                                .arg(QFileInfo(filePath).fileName());
    emit statusMessage(message);
    QMessageBox::information(this, QStringLiteral("导出完成"), message);
}

bool FlashcardDialog::isReviewing() const
{
    return m_stack != nullptr
        && m_stack->currentWidget() == m_reviewPage
        && !m_pendingCards.isEmpty()
        && m_currentIndex >= 0
        && m_currentIndex < m_pendingCards.size();
}

bool FlashcardDialog::dailyQuotaExhausted() const
{
    if (!m_store) {
        return false;
    }
    const DailyReviewStats today = m_store->dailyStatsFor(currentTimeMs());
    const int newLimit = m_store->dailyNewLimit();
    const int reviewLimit = m_store->dailyReviewLimit();
    const bool newReached = today.newCards > 0 && today.newCards >= newLimit;
    const bool reviewReached = today.reviewCards() > 0 && today.reviewCards() >= reviewLimit;
    return newReached || reviewReached;
}

bool FlashcardDialog::handleKey(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Escape:
        reject();
        return true;
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (isReviewing() && !m_answerShown) {
            showAnswer();
        }
        return true;
    case Qt::Key_1:
        if (isReviewing() && m_answerShown) {
            grade(FlashcardStore::GradeAgain);
            return true;
        }
        break;
    case Qt::Key_2:
        if (isReviewing() && m_answerShown) {
            grade(FlashcardStore::GradeHard);
            return true;
        }
        break;
    case Qt::Key_3:
        if (isReviewing() && m_answerShown) {
            grade(FlashcardStore::GradeGood);
            return true;
        }
        break;
    case Qt::Key_4:
        if (isReviewing() && m_answerShown) {
            grade(FlashcardStore::GradeEasy);
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

void FlashcardDialog::keyPressEvent(QKeyEvent* event)
{
    if (handleKey(event)) {
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

bool FlashcardDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (handleKey(keyEvent)) {
            keyEvent->accept();
            return true;
        }
    } else if (watched == m_questionLabel && event->type() == QEvent::MouseButtonRelease) {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton && isReviewing() && !m_answerShown) {
            showAnswer();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void FlashcardDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateHeatmap();
    }
}

} // namespace qingmo
