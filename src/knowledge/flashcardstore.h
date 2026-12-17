// QingMo - 闪卡间隔重复调度与状态存储
#pragma once

#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/**
 * 闪卡最小数据模型。
 *
 * 由工作区索引等卡片来源转换为该结构后传给复习界面；
 * 本模块只关心卡片标识与展示文本，不解析 Markdown 原文。
 */
struct FlashcardItem {
    /** 闪卡稳定 ID（同一卡片跨文件变更/重新扫描保持一致）。 */
    QString id;
    /** 来源笔记绝对路径，可为空。 */
    QString filePath;
    /** 问题文本。 */
    QString question;
    /** 答案文本。 */
    QString answer;
    /** 来源笔记行号；0 表示未知。 */
    int line = 0;
    /** 卡片标签（可选，用于牌组分组与 CSV 导出；空表示未标记）。 */
    QStringList tags;
};

/** 单张闪卡的复习状态。 */
struct FlashcardState {
    /** 卡片 ID。 */
    QString id;
    /** 到期时间（epoch 毫秒）；0 表示新卡。 */
    qint64 dueMs = 0;
    /** 当前复习间隔（天），Again 最小约 0.007 天（约 10 分钟）。 */
    double intervalDays = 0;
    /** 难度系数（ease），默认 2.5，下限 1.3。 */
    double ease = 2.5;
    /** 累计复习次数（含首次评分）。 */
    int reviews = 0;
    /** 累计遗忘次数（仅已有卡评 Again 时递增）。 */
    int lapses = 0;
};

/** 单个自然日的复习统计（用于每日上限与热力图）。 */
struct DailyReviewStats {
    /** 当日总复习次数。 */
    int reviews = 0;
    /** 其中新卡首次评分的次数。 */
    int newCards = 0;
    /** 评为“忘记”的次数。 */
    int again = 0;
    /** 评为“困难”的次数。 */
    int hard = 0;
    /** 评为“一般”的次数。 */
    int good = 0;
    /** 评为“简单”的次数。 */
    int easy = 0;

    /** 当日已有卡片（非新卡）复习次数，不小于 0。 */
    int reviewCards() const { return qMax(0, reviews - newCards); }
};

/** 牌组类型。 */
enum class DeckKind {
    /** 全部卡片。 */
    All,
    /** 按标签分组。 */
    Tag,
    /** 未标记标签的卡片。 */
    Untagged,
    /** 按来源文件夹分组。 */
    Folder,
    /** 按来源文件分组。 */
    File
};

/** 牌组描述（由卡片列表实时派生，不单独存储）。 */
struct FlashcardDeck {
    /** 稳定牌组 ID：all / tag:<小写标签> / untagged / folder:<目录> / file:<路径>。 */
    QString id;
    /** 下拉展示标题。 */
    QString title;
    /** 分组键（标签名、目录绝对路径或文件绝对路径；全部牌组为空）。 */
    QString key;
    /** 牌组类型。 */
    DeckKind kind = DeckKind::All;
    /** 牌组内卡片数量（含未到期卡）。 */
    int cardCount = 0;
};

/** CSV 导入遇到重复卡片时的处理策略。 */
enum class CsvDuplicatePolicy {
    /** 跳过重复行（默认）。 */
    Skip,
    /** 用 CSV 内容覆盖已有卡片（保留原 ID）。 */
    Overwrite
};

/** CSV 导入结果。 */
struct FlashcardCsvImportResult {
    /** 文件级解析是否成功（IO/空文件/引号未闭合等失败为 false）。 */
    bool ok = false;
    /** 应用导入后的完整卡片列表（原顺序 + 新卡追加）。 */
    QVector<FlashcardItem> mergedCards;
    /** 本次新增或被覆盖的卡片（用于写入 importedCards 持久化）。 */
    QVector<FlashcardItem> changedCards;
    /** 新增卡片数量。 */
    int imported = 0;
    /** 被覆盖的已有卡片数量。 */
    int overwritten = 0;
    /** 因重复被跳过的行数。 */
    int skippedDuplicates = 0;
    /** 内容无效（如 front/back 为空）的行数。 */
    int invalidRows = 0;
    /** 行级错误信息（含行号）；文件级失败时可为空。 */
    QStringList errors;
    /** 文件级错误原因（ok=false 时非空）。 */
    QString error;
};

/**
 * 闪卡状态存储与简化 SM-2 调度器。
 *
 * 调度规则（简化 SM-2）：
 * - `nowMs < 0` 时使用 `QDateTime::currentMSecsSinceEpoch()`。
 * - 新卡（无记录或 reviews == 0）：
 *   忘记 Again：间隔 0.007 天（约 10 分钟），ease = max(1.3, ease - 0.2)；
 *   困难 Hard：间隔 1 天；
 *   一般 Good：间隔 1 天；
 *   简单 Easy：间隔 4 天。
 * - 已有卡：
 *   忘记 Again：lapses+1，间隔 = max(0.007, 间隔 * 0.2)，ease = max(1.3, ease - 0.2)；
 *   困难 Hard：间隔 = max(1, 间隔 * 1.2)，ease = max(1.3, ease - 0.15)；
 *   一般 Good：间隔 = max(1, 间隔 * ease)；
 *   简单 Easy：ease += 0.15，间隔 = max(2, 间隔 * ease * 1.3)（使用更新后的 ease）。
 * - 每次评分 reviews+1；dueMs = now + intervalDays * 86400000（至少 1 分钟，防止立即重复到期）。
 * - 每次评分同时按本地日期累计到 reviewLog（当日总次数、新卡次数与各档评分次数）。
 *
 * JSON 格式（保持 version:1 兼容旧数据）：
 * {"version":1,"cards":{id:{"dueMs":...,"intervalDays":...,"ease":...,"reviews":...,"lapses":...}},
 *  "settings":{"dailyNewLimit":20,"dailyReviewLimit":100},
 *  "reviewLog":{"yyyy-MM-dd":{"reviews":0,"newCards":0,"again":0,"hard":0,"good":0,"easy":0}},
 *  "importedCards":[{"id":...,"question":...,"answer":...,"tags":[...],"filePath":...,"line":0}]}。
 * 旧文件缺少 settings/reviewLog/importedCards 时加载成功并使用默认值，保存时自动补齐。
 */
class FlashcardStore {
public:
    /** 评分档位：忘记（10 分钟 / 大幅缩短间隔）。 */
    static constexpr int GradeAgain = 0;
    /** 评分档位：困难（小幅缩短 ease）。 */
    static constexpr int GradeHard = 1;
    /** 评分档位：一般（按 ease 增长间隔）。 */
    static constexpr int GradeGood = 2;
    /** 评分档位：简单（提高 ease 并拉长间隔）。 */
    static constexpr int GradeEasy = 3;
    /** 默认每日新卡上限。 */
    static constexpr int kDefaultDailyNewLimit = 20;
    /** 默认每日复习上限。 */
    static constexpr int kDefaultDailyReviewLimit = 100;
    /** 每日上限最大值。 */
    static constexpr int kMaxDailyLimit = 9999;

    /**
     * 绑定状态文件路径。
     * @param filePath 复习状态 JSON 文件路径；为空时仅可做内存状态（save 返回 false）。
     */
    explicit FlashcardStore(const QString& filePath);

    /** 返回状态文件路径。 */
    QString filePath() const;

    /**
     * 从磁盘加载复习状态。
     * 文件不存在、JSON 损坏、版本不符或 cards 结构非法均返回 false，并清空为空的内部状态
     * （同时重置日志、导入卡与每日上限为默认值）。缺失的可选扩展字段使用默认值。
     * @return 加载成功返回 true。
     */
    bool load();

    /**
     * 使用 QSaveFile 原子写入 JSON 状态文件，自动创建父目录。
     * @return 写入成功返回 true；路径为空或 IO 失败返回 false。
     */
    bool save() const;

    /** 返回全部闪卡状态的副本。 */
    QHash<QString, FlashcardState> states() const;

    /**
     * 查询单张闪卡状态。
     * @param id 卡片 ID。
     * @return 已存在则返回记录；不存在时返回默认新卡状态（id 已填、reviews=0）。
     */
    FlashcardState stateFor(const QString& id) const;

    /**
     * 判断卡片当前是否到期。
     * 无记录视为新卡，始终到期；已有记录按 dueMs <= nowMs 判断。
     * @param id 卡片 ID。
     * @param nowMs 当前时间（epoch 毫秒）；< 0 时使用当前系统时间。
     * @return 到期返回 true。
     */
    bool isDue(const QString& id, qint64 nowMs) const;

    /**
     * 记录一次复习评分并按简化 SM-2 规则更新到期时间，同时累计当日复习日志。
     * 越界评分会被收敛到 [GradeAgain, GradeEasy]。
     * @param id 卡片 ID。
     * @param grade 评分档位（GradeAgain/GradeHard/GradeGood/GradeEasy）。
     * @param nowMs 本次复习时间（epoch 毫秒）；< 0 时使用当前系统时间。
     */
    void recordReview(const QString& id, int grade, qint64 nowMs = -1);

    /**
     * 统计当前到期卡片数量（按输入项计数，含新卡）。
     * @param all 全部候选闪卡。
     * @param nowMs 当前时间（epoch 毫秒）；< 0 时使用当前系统时间。
     */
    int dueCount(const QVector<FlashcardItem>& all, qint64 nowMs = -1) const;

    /**
     * 过滤出当前到期闪卡，保持输入顺序（含无记录的新卡）。
     * @param all 全部候选闪卡。
     * @param nowMs 当前时间（epoch 毫秒）；< 0 时使用当前系统时间。
     */
    QVector<FlashcardItem> dueItems(const QVector<FlashcardItem>& all, qint64 nowMs = -1) const;

    /**
     * 重置单张卡片的复习状态（恢复为新卡）。
     * @param id 卡片 ID；不存在时静默忽略。
     */
    void resetCard(const QString& id);

    /** 清空全部闪卡复习状态、复习日志与导入卡片（不影响每日上限设置）。 */
    void resetAll();

    /** 当前每日新卡上限（默认 20）。 */
    int dailyNewLimit() const;
    /** 当前每日复习上限（默认 100）。 */
    int dailyReviewLimit() const;
    /**
     * 设置每日新卡/复习上限（仅修改内存，需 save() 持久化；负数按 0，超过 9999 截断）。
     */
    void setDailyLimits(int newLimit, int reviewLimit);

    /**
     * 将时间戳转换为本地日期键 yyyy-MM-dd。
     * @param nowMs epoch 毫秒；< 0 时使用当前系统时间。
     */
    static QString dateKey(qint64 nowMs = -1);

    /** 查询指定日期键的复习统计；无记录返回全 0。 */
    DailyReviewStats dailyStats(const QString& dateKey) const;
    /** 查询 nowMs 所在本地日期的复习统计。 */
    DailyReviewStats dailyStatsFor(qint64 nowMs = -1) const;
    /** 返回全部复习日志副本（键为 yyyy-MM-dd）。 */
    QMap<QString, DailyReviewStats> reviewLog() const;
    /**
     * 返回最近 days 天（含今天）的每日统计，按时间从旧到新排列，长度恒为 days。
     * @param days 天数；<=0 返回空列表，上限 3650 防止异常占用。
     * @param nowMs 基准时间；< 0 时使用当前系统时间。
     */
    QVector<DailyReviewStats> recentDailyStats(int days, qint64 nowMs = -1) const;
    /** 清空指定日期键的复习统计（用于“重置今日”）。 */
    void resetDailyStats(const QString& dateKey);

    /** 返回通过 CSV 导入并持久化的卡片副本。 */
    QVector<FlashcardItem> importedCards() const;
    /** 设置通过 CSV 导入保存的卡片（仅修改内存，需 save() 持久化）。 */
    void setImportedCards(const QVector<FlashcardItem>& cards);

    /** 由卡片列表派生牌组（全部 → 标签 → 无标签 → 文件夹 → 文件）。 */
    static QVector<FlashcardDeck> buildDecks(const QVector<FlashcardItem>& cards);
    /** 按牌组 ID 过滤卡片，保持输入顺序；未知/空 ID 回退全部卡片。 */
    static QVector<FlashcardItem> filterByDeck(const QVector<FlashcardItem>& cards,
                                               const QString& deckId);
    /**
     * 将持久化的导入卡片合并进工作区卡片列表：
     * 同 ID 时用导入内容覆盖（保留原 filePath/line 若导入为空），否则按 front+back 去重后追加。
     */
    static QVector<FlashcardItem> mergeImportedCards(const QVector<FlashcardItem>& base,
                                                     const QVector<FlashcardItem>& imported);

    /**
     * 导出卡片为 CSV 文本（UTF-8 BOM + CRLF + RFC4180 转义）。
     * 表头固定为 front,back,tags,deck,source,id；tags 以分号连接；deck 使用 deckTitle（空时“全部卡片”）。
     */
    static QByteArray exportCsv(const QVector<FlashcardItem>& cards,
                                const QString& deckTitle = QString());
    /**
     * 将 CSV 文本原子写入文件（自动创建父目录）。
     * @return 成功返回 true；路径为空或 IO 失败返回 false 并写入 error。
     */
    bool exportCsvToFile(const QString& filePath,
                         const QVector<FlashcardItem>& cards,
                         const QString& deckTitle = QString(),
                         QString* error = nullptr) const;

    /**
     * 解析 CSV 字节并与 existing 合并（不写盘）。
     * 支持 UTF-8 BOM、LF/CRLF/CR、带引号多行字段、"" 转义、空行跳过、表头别名与无表头默认列序。
     * 行级错误记入 invalidRows/errors 并继续解析；文件级错误返回 ok=false。
     */
    static FlashcardCsvImportResult importCsv(const QByteArray& data,
                                              const QVector<FlashcardItem>& existing,
                                              CsvDuplicatePolicy policy = CsvDuplicatePolicy::Skip);
    /** 从文件读取 CSV 并导入（文件缺失/读取失败返回 ok=false）。 */
    static FlashcardCsvImportResult importCsvFile(const QString& filePath,
                                                  const QVector<FlashcardItem>& existing,
                                                  CsvDuplicatePolicy policy = CsvDuplicatePolicy::Skip);

    /**
     * 热力图强度等级 0~4：0 次=0；1~4=1；5~9=2；10~19=3；>=20=4。
     */
    static int heatmapLevelForCount(int count);

private:
    /** 状态文件路径。 */
    QString m_filePath;
    /** 按卡片 ID 保存的复习状态。 */
    QHash<QString, FlashcardState> m_states;
    /** 每日新卡上限。 */
    int m_dailyNewLimit = kDefaultDailyNewLimit;
    /** 每日复习上限。 */
    int m_dailyReviewLimit = kDefaultDailyReviewLimit;
    /** 按本地日期键保存的复习日志。 */
    QMap<QString, DailyReviewStats> m_reviewLog;
    /** 通过 CSV 导入保存的卡片。 */
    QVector<FlashcardItem> m_importedCards;
};

} // namespace qingmo
