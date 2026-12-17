// QingMo - 闪卡间隔重复调度与状态存储实现
#include "knowledge/flashcardstore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace qingmo {

namespace {

/** 状态 JSON 格式版本（保持 1 以兼容旧数据）。 */
const int kStateVersion = 1;

/** 一天的毫秒数。 */
const double kMsPerDay = 86400000.0;

/** Again 的最小间隔（天），约 10 分钟。 */
const double kAgainIntervalDays = 0.007;

/** 到期时间最小增量（毫秒），至少 1 分钟防止立即重复到期。 */
const qint64 kMinDueMs = 60000;

/** ease 下限。 */
const double kMinEase = 1.3;

/** CSV 文件最大读取字节数（10 MiB）。 */
const qint64 kMaxCsvBytes = 10 * 1024 * 1024;

/** 将负值时间参数替换为当前系统时间。 */
qint64 resolveNow(qint64 nowMs)
{
    return nowMs < 0 ? QDateTime::currentMSecsSinceEpoch() : nowMs;
}

/** 将每日上限收敛到 [0, kMaxDailyLimit]。 */
int clampDailyLimit(int value)
{
    return qBound(0, value, FlashcardStore::kMaxDailyLimit);
}

/** 读取必填数值字段；缺失、类型不符或非有限数返回 false。 */
bool readNumber(const QJsonObject& obj, const QString& key, double* out)
{
    const QJsonValue value = obj.value(key);
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number)) {
        return false;
    }
    *out = number;
    return true;
}

/** 读取必填非负整数字段。 */
bool readNonNegativeInt(const QJsonObject& obj, const QString& key, int* out)
{
    double raw = 0;
    if (!readNumber(obj, key, &raw)) {
        return false;
    }
    if (raw < 0 || std::floor(raw) != raw) {
        return false;
    }
    if (raw > static_cast<double>(std::numeric_limits<int>::max())) {
        return false;
    }
    *out = static_cast<int>(raw);
    return true;
}

/** 读取可选非负整数字段；字段缺失时写入默认值并返回 true。 */
bool readOptionalNonNegativeInt(const QJsonObject& obj, const QString& key, int defaultValue,
                                int* out)
{
    if (!obj.contains(key)) {
        *out = defaultValue;
        return true;
    }
    return readNonNegativeInt(obj, key, out);
}

/** 解析单张卡片状态对象，字段缺失或取值非法视为文件损坏。 */
bool parseCardState(const QString& id, const QJsonValue& value, FlashcardState* out)
{
    if (!value.isObject()) {
        return false;
    }
    const QJsonObject obj = value.toObject();

    double dueRaw = 0;
    double intervalDays = 0;
    double ease = 0;
    int reviews = 0;
    int lapses = 0;
    if (!readNumber(obj, QStringLiteral("dueMs"), &dueRaw)) {
        return false;
    }
    if (dueRaw < 0 || dueRaw > 9.0e15 || std::floor(dueRaw) != dueRaw) {
        return false;
    }
    if (!readNumber(obj, QStringLiteral("intervalDays"), &intervalDays) || intervalDays < 0) {
        return false;
    }
    if (!readNumber(obj, QStringLiteral("ease"), &ease) || ease <= 0) {
        return false;
    }
    if (!readNonNegativeInt(obj, QStringLiteral("reviews"), &reviews)) {
        return false;
    }
    if (!readNonNegativeInt(obj, QStringLiteral("lapses"), &lapses)) {
        return false;
    }

    FlashcardState state;
    state.id = id;
    state.dueMs = static_cast<qint64>(dueRaw);
    state.intervalDays = intervalDays;
    state.ease = ease;
    state.reviews = reviews;
    state.lapses = lapses;
    *out = state;
    return true;
}

/** 解析单日复习统计对象；可选字段非法视为该条无效。 */
bool parseDailyStats(const QJsonValue& value, DailyReviewStats* out)
{
    if (!value.isObject()) {
        return false;
    }
    const QJsonObject obj = value.toObject();
    DailyReviewStats stats;
    if (!readOptionalNonNegativeInt(obj, QStringLiteral("reviews"), 0, &stats.reviews)) {
        return false;
    }
    if (!readOptionalNonNegativeInt(obj, QStringLiteral("newCards"), 0, &stats.newCards)) {
        return false;
    }
    if (!readOptionalNonNegativeInt(obj, QStringLiteral("again"), 0, &stats.again)) {
        return false;
    }
    if (!readOptionalNonNegativeInt(obj, QStringLiteral("hard"), 0, &stats.hard)) {
        return false;
    }
    if (!readOptionalNonNegativeInt(obj, QStringLiteral("good"), 0, &stats.good)) {
        return false;
    }
    if (!readOptionalNonNegativeInt(obj, QStringLiteral("easy"), 0, &stats.easy)) {
        return false;
    }
    *out = stats;
    return true;
}

/** 解析导入卡片对象；结构非法返回 false（调用方跳过该条）。 */
bool parseImportedCard(const QJsonValue& value, FlashcardItem* out)
{
    if (!value.isObject()) {
        return false;
    }
    const QJsonObject obj = value.toObject();
    FlashcardItem item;
    item.id = obj.value(QStringLiteral("id")).toString();
    item.question = obj.value(QStringLiteral("question")).toString();
    item.answer = obj.value(QStringLiteral("answer")).toString();
    item.filePath = obj.value(QStringLiteral("filePath")).toString();
    const QJsonValue lineValue = obj.value(QStringLiteral("line"));
    if (lineValue.isDouble()) {
        const double raw = lineValue.toDouble();
        if (raw >= 0 && raw <= static_cast<double>(std::numeric_limits<int>::max())) {
            item.line = static_cast<int>(raw);
        }
    }
    const QJsonValue tagsValue = obj.value(QStringLiteral("tags"));
    if (tagsValue.isArray()) {
        const QJsonArray tags = tagsValue.toArray();
        QSet<QString> seen;
        for (const QJsonValue& tagValue : tags) {
            if (!tagValue.isString()) {
                continue;
            }
            const QString tag = tagValue.toString().trimmed();
            if (tag.isEmpty() || seen.contains(tag.toLower())) {
                continue;
            }
            seen.insert(tag.toLower());
            item.tags.append(tag);
        }
    }
    if (item.id.trimmed().isEmpty() || item.question.trimmed().isEmpty()) {
        return false;
    }
    item.id = item.id.trimmed();
    *out = item;
    return true;
}

/** CSV 字段转义（RFC4180）：含逗号/引号/换行时加双引号并把内部引号双写。 */
QString csvEscapeField(const QString& field)
{
    if (!field.contains(QLatin1Char(','))
        && !field.contains(QLatin1Char('"'))
        && !field.contains(QLatin1Char('\n'))
        && !field.contains(QLatin1Char('\r'))) {
        return field;
    }
    QString escaped = field;
    escaped.replace(QStringLiteral("\""), QStringLiteral("\"\""));
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

/** CSV 解析结果中的一条记录。 */
struct CsvRecord {
    QStringList fields;
    /** 记录起始行号（1 起始）。 */
    int line = 1;
};

/** 按 RFC4180 解析 CSV 文本（已去除 BOM 并归一化换行为 LF）。 */
bool parseCsvRecords(const QString& text, QVector<CsvRecord>* records, QString* error)
{
    records->clear();
    const int n = text.size();
    int i = 0;
    int line = 1;
    int recordLine = 1;
    bool inQuotes = false;
    bool recordStarted = false;
    QStringList fields;
    QString field;

    const auto finishRecord = [&]() {
        if (!recordStarted && fields.isEmpty() && field.isEmpty()) {
            return;
        }
        fields.append(field);
        CsvRecord record;
        record.fields = fields;
        record.line = recordLine;
        bool allBlank = true;
        for (const QString& value : record.fields) {
            if (!value.trimmed().isEmpty()) {
                allBlank = false;
                break;
            }
        }
        if (!allBlank) {
            records->append(record);
        }
        fields.clear();
        field.clear();
        recordStarted = false;
    };

    while (i < n) {
        const QChar c = text.at(i);
        if (inQuotes) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < n && text.at(i + 1) == QLatin1Char('"')) {
                    field.append(QLatin1Char('"'));
                    i += 2;
                    continue;
                }
                inQuotes = false;
                ++i;
                continue;
            }
            if (c == QLatin1Char('\n')) {
                ++line;
            }
            field.append(c);
            ++i;
            continue;
        }

        if (c == QLatin1Char('"') && field.isEmpty()) {
            inQuotes = true;
            recordStarted = true;
            ++i;
            continue;
        }
        if (c == QLatin1Char(',')) {
            fields.append(field);
            field.clear();
            recordStarted = true;
            ++i;
            continue;
        }
        if (c == QLatin1Char('\n')) {
            finishRecord();
            ++i;
            ++line;
            recordLine = line;
            continue;
        }
        recordStarted = true;
        field.append(c);
        ++i;
    }

    if (inQuotes) {
        if (error) {
            *error = QStringLiteral("CSV 格式错误：第 %1 行起的记录引号未闭合").arg(recordLine);
        }
        records->clear();
        return false;
    }
    finishRecord();
    return true;
}

/** 拆分 CSV tags 字段：支持 ; | , 分隔，去 #、去空、大小写不敏感去重。 */
QStringList parseCsvTags(const QString& raw)
{
    static const QRegularExpression sep(QStringLiteral("[;|,]"));
    QStringList tags;
    QSet<QString> seen;
    const QStringList parts = raw.split(sep, Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        QString tag = part.trimmed();
        if (tag.startsWith(QLatin1Char('#'))) {
            tag.remove(0, 1);
        }
        tag = tag.trimmed();
        if (tag.isEmpty() || seen.contains(tag.toLower())) {
            continue;
        }
        seen.insert(tag.toLower());
        tags.append(tag);
    }
    return tags;
}

/** 规范化卡片标签列表（去空白、去 #、去重、保留首次写法）。 */
QStringList normalizedCardTags(const QStringList& raw)
{
    QStringList tags;
    QSet<QString> seen;
    for (const QString& part : raw) {
        QString tag = part.trimmed();
        if (tag.startsWith(QLatin1Char('#'))) {
            tag.remove(0, 1);
        }
        tag = tag.trimmed();
        if (tag.isEmpty() || seen.contains(tag.toLower())) {
            continue;
        }
        seen.insert(tag.toLower());
        tags.append(tag);
    }
    return tags;
}

/** 由 front/back 生成稳定的 CSV 卡片 ID。 */
QString generatedCsvCardId(const QString& question, const QString& answer)
{
    const QByteArray hash = QCryptographicHash::hash(
        (question + QLatin1Char('\n') + answer).toUtf8(), QCryptographicHash::Sha1);
    return QStringLiteral("csv-") + QString::fromLatin1(hash.toHex().left(16));
}

/** 清理文件路径为规范绝对路径；空串返回空串。 */
QString cleanedAbsPath(const QString& path)
{
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

/** 卡片来源文件夹（规范绝对路径）；无路径返回空串。 */
QString cardFolderPath(const FlashcardItem& item)
{
    const QString abs = cleanedAbsPath(item.filePath);
    if (abs.isEmpty()) {
        return QString();
    }
    return QFileInfo(abs).absolutePath();
}

} // namespace

FlashcardStore::FlashcardStore(const QString& filePath)
    : m_filePath(filePath)
{
}

QString FlashcardStore::filePath() const
{
    return m_filePath;
}

bool FlashcardStore::load()
{
    // 加载失败时必须保持空状态，因此先清空旧数据，再解析到临时表。
    m_states.clear();
    m_reviewLog.clear();
    m_importedCards.clear();
    m_dailyNewLimit = kDefaultDailyNewLimit;
    m_dailyReviewLimit = kDefaultDailyReviewLimit;
    if (m_filePath.isEmpty()) {
        return false;
    }
    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray bytes = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonObject root = doc.object();
    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble()
        || versionValue.toDouble() != static_cast<double>(kStateVersion)) {
        return false;
    }
    const QJsonValue cardsValue = root.value(QStringLiteral("cards"));
    if (!cardsValue.isObject()) {
        return false;
    }

    const QJsonObject cards = cardsValue.toObject();
    QHash<QString, FlashcardState> parsed;
    parsed.reserve(cards.size());
    for (auto it = cards.constBegin(); it != cards.constEnd(); ++it) {
        FlashcardState state;
        if (!parseCardState(it.key(), it.value(), &state)) {
            return false;
        }
        parsed.insert(it.key(), state);
    }

    // 可选扩展字段：缺失使用默认值，非法项忽略以兼容旧数据与部分损坏文件
    int newLimit = kDefaultDailyNewLimit;
    int reviewLimit = kDefaultDailyReviewLimit;
    const QJsonValue settingsValue = root.value(QStringLiteral("settings"));
    if (settingsValue.isObject()) {
        const QJsonObject settings = settingsValue.toObject();
        int parsedNew = kDefaultDailyNewLimit;
        int parsedReview = kDefaultDailyReviewLimit;
        if (readOptionalNonNegativeInt(settings, QStringLiteral("dailyNewLimit"),
                                       kDefaultDailyNewLimit, &parsedNew)) {
            newLimit = clampDailyLimit(parsedNew);
        }
        if (readOptionalNonNegativeInt(settings, QStringLiteral("dailyReviewLimit"),
                                       kDefaultDailyReviewLimit, &parsedReview)) {
            reviewLimit = clampDailyLimit(parsedReview);
        }
    }

    QMap<QString, DailyReviewStats> parsedLog;
    const QJsonValue logValue = root.value(QStringLiteral("reviewLog"));
    if (logValue.isObject()) {
        const QJsonObject logObj = logValue.toObject();
        for (auto it = logObj.constBegin(); it != logObj.constEnd(); ++it) {
            const QString key = it.key().trimmed();
            DailyReviewStats stats;
            if (key.isEmpty() || !parseDailyStats(it.value(), &stats)) {
                continue;
            }
            parsedLog.insert(key, stats);
        }
    }

    QVector<FlashcardItem> parsedImported;
    const QJsonValue importedValue = root.value(QStringLiteral("importedCards"));
    if (importedValue.isArray()) {
        QSet<QString> seenIds;
        const QJsonArray importedArray = importedValue.toArray();
        for (const QJsonValue& itemValue : importedArray) {
            FlashcardItem item;
            if (!parseImportedCard(itemValue, &item)) {
                continue;
            }
            if (seenIds.contains(item.id)) {
                continue;
            }
            seenIds.insert(item.id);
            parsedImported.append(item);
        }
    }

    m_states = parsed;
    m_dailyNewLimit = newLimit;
    m_dailyReviewLimit = reviewLimit;
    m_reviewLog = parsedLog;
    m_importedCards = parsedImported;
    return true;
}

bool FlashcardStore::save() const
{
    if (m_filePath.isEmpty()) {
        return false;
    }
    const QString parentDir = QFileInfo(m_filePath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return false;
    }

    QJsonObject cards;
    for (auto it = m_states.constBegin(); it != m_states.constEnd(); ++it) {
        const FlashcardState& state = it.value();
        QJsonObject obj;
        obj.insert(QStringLiteral("dueMs"), state.dueMs);
        obj.insert(QStringLiteral("intervalDays"), state.intervalDays);
        obj.insert(QStringLiteral("ease"), state.ease);
        obj.insert(QStringLiteral("reviews"), state.reviews);
        obj.insert(QStringLiteral("lapses"), state.lapses);
        cards.insert(it.key(), obj);
    }

    QJsonObject settings;
    settings.insert(QStringLiteral("dailyNewLimit"), m_dailyNewLimit);
    settings.insert(QStringLiteral("dailyReviewLimit"), m_dailyReviewLimit);

    QJsonObject reviewLog;
    for (auto it = m_reviewLog.constBegin(); it != m_reviewLog.constEnd(); ++it) {
        const DailyReviewStats& stats = it.value();
        QJsonObject obj;
        obj.insert(QStringLiteral("reviews"), stats.reviews);
        obj.insert(QStringLiteral("newCards"), stats.newCards);
        obj.insert(QStringLiteral("again"), stats.again);
        obj.insert(QStringLiteral("hard"), stats.hard);
        obj.insert(QStringLiteral("good"), stats.good);
        obj.insert(QStringLiteral("easy"), stats.easy);
        reviewLog.insert(it.key(), obj);
    }

    QJsonArray importedCards;
    for (const FlashcardItem& item : m_importedCards) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), item.id);
        obj.insert(QStringLiteral("question"), item.question);
        obj.insert(QStringLiteral("answer"), item.answer);
        obj.insert(QStringLiteral("filePath"), item.filePath);
        obj.insert(QStringLiteral("line"), item.line);
        QJsonArray tags;
        for (const QString& tag : item.tags) {
            tags.append(tag);
        }
        obj.insert(QStringLiteral("tags"), tags);
        importedCards.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kStateVersion);
    root.insert(QStringLiteral("cards"), cards);
    root.insert(QStringLiteral("settings"), settings);
    root.insert(QStringLiteral("reviewLog"), reviewLog);
    root.insert(QStringLiteral("importedCards"), importedCards);

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QHash<QString, FlashcardState> FlashcardStore::states() const
{
    return m_states;
}

FlashcardState FlashcardStore::stateFor(const QString& id) const
{
    const auto it = m_states.constFind(id);
    if (it != m_states.constEnd()) {
        return it.value();
    }
    FlashcardState state;
    state.id = id;
    return state;
}

bool FlashcardStore::isDue(const QString& id, qint64 nowMs) const
{
    const qint64 now = resolveNow(nowMs);
    const auto it = m_states.constFind(id);
    if (it == m_states.constEnd()) {
        return true;
    }
    return it.value().dueMs <= now;
}

void FlashcardStore::recordReview(const QString& id, int grade, qint64 nowMs)
{
    const qint64 now = resolveNow(nowMs);
    if (grade < GradeAgain) {
        grade = GradeAgain;
    } else if (grade > GradeEasy) {
        grade = GradeEasy;
    }

    auto it = m_states.find(id);
    FlashcardState state;
    if (it != m_states.end()) {
        state = it.value();
    }
    state.id = id;

    // 无记录或复习次数为 0 视为新卡，走首次调度规则。
    const bool isNew = (it == m_states.end()) || state.reviews <= 0;
    if (isNew) {
        switch (grade) {
        case GradeAgain:
            state.intervalDays = kAgainIntervalDays;
            state.ease = qMax(kMinEase, state.ease - 0.2);
            break;
        case GradeHard:
            state.intervalDays = 1.0;
            break;
        case GradeGood:
            state.intervalDays = 1.0;
            break;
        case GradeEasy:
        default:
            state.intervalDays = 4.0;
            break;
        }
    } else {
        switch (grade) {
        case GradeAgain:
            state.lapses += 1;
            state.intervalDays = qMax(kAgainIntervalDays, state.intervalDays * 0.2);
            state.ease = qMax(kMinEase, state.ease - 0.2);
            break;
        case GradeHard:
            state.intervalDays = qMax(1.0, state.intervalDays * 1.2);
            state.ease = qMax(kMinEase, state.ease - 0.15);
            break;
        case GradeGood:
            state.intervalDays = qMax(1.0, state.intervalDays * state.ease);
            break;
        case GradeEasy:
        default:
            state.ease += 0.15;
            state.intervalDays = qMax(2.0, state.intervalDays * state.ease * 1.3);
            break;
        }
    }

    state.reviews += 1;
    const qint64 intervalMs = qMax(
        kMinDueMs, static_cast<qint64>(state.intervalDays * kMsPerDay));
    state.dueMs = now + intervalMs;
    m_states.insert(id, state);

    // 当日复习日志
    DailyReviewStats& day = m_reviewLog[dateKey(now)];
    day.reviews += 1;
    if (isNew) {
        day.newCards += 1;
    }
    switch (grade) {
    case GradeAgain:
        day.again += 1;
        break;
    case GradeHard:
        day.hard += 1;
        break;
    case GradeGood:
        day.good += 1;
        break;
    case GradeEasy:
    default:
        day.easy += 1;
        break;
    }
}

int FlashcardStore::dueCount(const QVector<FlashcardItem>& all, qint64 nowMs) const
{
    return dueItems(all, nowMs).size();
}

QVector<FlashcardItem> FlashcardStore::dueItems(const QVector<FlashcardItem>& all,
                                                qint64 nowMs) const
{
    const qint64 now = resolveNow(nowMs);
    QVector<FlashcardItem> result;
    result.reserve(all.size());
    for (const FlashcardItem& item : all) {
        if (isDue(item.id, now)) {
            result.append(item);
        }
    }
    return result;
}

void FlashcardStore::resetCard(const QString& id)
{
    m_states.remove(id);
}

void FlashcardStore::resetAll()
{
    m_states.clear();
    m_reviewLog.clear();
    m_importedCards.clear();
}

int FlashcardStore::dailyNewLimit() const
{
    return m_dailyNewLimit;
}

int FlashcardStore::dailyReviewLimit() const
{
    return m_dailyReviewLimit;
}

void FlashcardStore::setDailyLimits(int newLimit, int reviewLimit)
{
    m_dailyNewLimit = clampDailyLimit(newLimit);
    m_dailyReviewLimit = clampDailyLimit(reviewLimit);
}

QString FlashcardStore::dateKey(qint64 nowMs)
{
    const qint64 now = resolveNow(nowMs);
    return QDateTime::fromMSecsSinceEpoch(now).date().toString(Qt::ISODate);
}

DailyReviewStats FlashcardStore::dailyStats(const QString& dateKey) const
{
    return m_reviewLog.value(dateKey);
}

DailyReviewStats FlashcardStore::dailyStatsFor(qint64 nowMs) const
{
    return m_reviewLog.value(dateKey(nowMs));
}

QMap<QString, DailyReviewStats> FlashcardStore::reviewLog() const
{
    return m_reviewLog;
}

QVector<DailyReviewStats> FlashcardStore::recentDailyStats(int days, qint64 nowMs) const
{
    QVector<DailyReviewStats> result;
    if (days <= 0) {
        return result;
    }
    const int clampedDays = qMin(days, 3650);
    const qint64 now = resolveNow(nowMs);
    const QDate endDate = QDateTime::fromMSecsSinceEpoch(now).date();
    result.reserve(clampedDays);
    for (int offset = clampedDays - 1; offset >= 0; --offset) {
        const QDate date = endDate.addDays(-offset);
        result.append(m_reviewLog.value(date.toString(Qt::ISODate)));
    }
    return result;
}

void FlashcardStore::resetDailyStats(const QString& dateKey)
{
    m_reviewLog.remove(dateKey);
}

QVector<FlashcardItem> FlashcardStore::importedCards() const
{
    return m_importedCards;
}

void FlashcardStore::setImportedCards(const QVector<FlashcardItem>& cards)
{
    m_importedCards = cards;
}

QVector<FlashcardDeck> FlashcardStore::buildDecks(const QVector<FlashcardItem>& cards)
{
    QVector<FlashcardDeck> decks;

    FlashcardDeck allDeck;
    allDeck.id = QStringLiteral("all");
    allDeck.title = QStringLiteral("全部卡片");
    allDeck.kind = DeckKind::All;
    allDeck.cardCount = cards.size();
    decks.append(allDeck);

    struct TagBucket {
        QString title;
        int count = 0;
    };
    QMap<QString, TagBucket> tagBuckets;
    int untaggedCount = 0;
    QMap<QString, int> folderCounts;
    QMap<QString, int> fileCounts;

    for (const FlashcardItem& card : cards) {
        const QStringList tags = normalizedCardTags(card.tags);
        if (tags.isEmpty()) {
            ++untaggedCount;
        } else {
            for (const QString& tag : tags) {
                const QString key = tag.toLower();
                auto it = tagBuckets.find(key);
                if (it == tagBuckets.end()) {
                    TagBucket bucket;
                    bucket.title = tag;
                    bucket.count = 1;
                    tagBuckets.insert(key, bucket);
                } else {
                    it->count += 1;
                }
            }
        }
        const QString folder = cardFolderPath(card);
        if (!folder.isEmpty()) {
            folderCounts[folder] += 1;
        }
        const QString file = cleanedAbsPath(card.filePath);
        if (!file.isEmpty()) {
            fileCounts[file] += 1;
        }
    }

    QVector<FlashcardDeck> tagDecks;
    for (auto it = tagBuckets.constBegin(); it != tagBuckets.constEnd(); ++it) {
        FlashcardDeck deck;
        deck.id = QStringLiteral("tag:") + it.key();
        deck.title = QStringLiteral("标签：") + it.value().title;
        deck.key = it.value().title;
        deck.kind = DeckKind::Tag;
        deck.cardCount = it.value().count;
        tagDecks.append(deck);
    }
    std::sort(tagDecks.begin(), tagDecks.end(), [](const FlashcardDeck& a, const FlashcardDeck& b) {
        const int cmp = a.title.compare(b.title, Qt::CaseInsensitive);
        return cmp != 0 ? cmp < 0 : a.id < b.id;
    });
    for (const FlashcardDeck& deck : tagDecks) {
        decks.append(deck);
    }
    if (untaggedCount > 0) {
        FlashcardDeck untagged;
        untagged.id = QStringLiteral("untagged");
        untagged.title = QStringLiteral("无标签");
        untagged.kind = DeckKind::Untagged;
        untagged.cardCount = untaggedCount;
        decks.append(untagged);
    }

    QVector<FlashcardDeck> folderDecks;
    for (auto it = folderCounts.constBegin(); it != folderCounts.constEnd(); ++it) {
        FlashcardDeck deck;
        deck.id = QStringLiteral("folder:") + it.key();
        deck.key = it.key();
        const QString dirName = QDir(it.key()).dirName();
        deck.title = dirName.isEmpty() ? it.key() : dirName;
        deck.kind = DeckKind::Folder;
        deck.cardCount = it.value();
        folderDecks.append(deck);
    }
    std::sort(folderDecks.begin(), folderDecks.end(),
              [](const FlashcardDeck& a, const FlashcardDeck& b) {
                  const int cmp = a.title.compare(b.title, Qt::CaseInsensitive);
                  return cmp != 0 ? cmp < 0 : a.key < b.key;
              });
    for (const FlashcardDeck& deck : folderDecks) {
        decks.append(deck);
    }

    QVector<FlashcardDeck> fileDecks;
    for (auto it = fileCounts.constBegin(); it != fileCounts.constEnd(); ++it) {
        FlashcardDeck deck;
        deck.id = QStringLiteral("file:") + it.key();
        deck.key = it.key();
        const QString fileName = QFileInfo(it.key()).fileName();
        deck.title = fileName.isEmpty() ? it.key() : fileName;
        deck.kind = DeckKind::File;
        deck.cardCount = it.value();
        fileDecks.append(deck);
    }
    std::sort(fileDecks.begin(), fileDecks.end(),
              [](const FlashcardDeck& a, const FlashcardDeck& b) {
                  const int cmp = a.title.compare(b.title, Qt::CaseInsensitive);
                  return cmp != 0 ? cmp < 0 : a.key < b.key;
              });
    for (const FlashcardDeck& deck : fileDecks) {
        decks.append(deck);
    }
    return decks;
}

QVector<FlashcardItem> FlashcardStore::filterByDeck(const QVector<FlashcardItem>& cards,
                                                    const QString& deckId)
{
    if (deckId.isEmpty() || deckId == QStringLiteral("all")) {
        return cards;
    }
    QVector<FlashcardItem> result;
    if (deckId == QStringLiteral("untagged")) {
        for (const FlashcardItem& card : cards) {
            if (normalizedCardTags(card.tags).isEmpty()) {
                result.append(card);
            }
        }
        return result;
    }
    if (deckId.startsWith(QStringLiteral("tag:"))) {
        const QString target = deckId.mid(4).toLower();
        if (target.isEmpty()) {
            return cards;
        }
        for (const FlashcardItem& card : cards) {
            const QStringList tags = normalizedCardTags(card.tags);
            bool matched = false;
            for (const QString& tag : tags) {
                if (tag.toLower() == target) {
                    matched = true;
                    break;
                }
            }
            if (matched) {
                result.append(card);
            }
        }
        return result;
    }
    if (deckId.startsWith(QStringLiteral("folder:"))) {
        const QString target = deckId.mid(7);
        for (const FlashcardItem& card : cards) {
            if (!target.isEmpty() && cardFolderPath(card) == target) {
                result.append(card);
            }
        }
        return result;
    }
    if (deckId.startsWith(QStringLiteral("file:"))) {
        const QString target = deckId.mid(5);
        for (const FlashcardItem& card : cards) {
            if (!target.isEmpty() && cleanedAbsPath(card.filePath) == target) {
                result.append(card);
            }
        }
        return result;
    }
    return cards;
}

QVector<FlashcardItem> FlashcardStore::mergeImportedCards(const QVector<FlashcardItem>& base,
                                                          const QVector<FlashcardItem>& imported)
{
    QVector<FlashcardItem> result = base;
    for (const FlashcardItem& item : imported) {
        if (item.id.trimmed().isEmpty()) {
            continue;
        }
        int existingIndex = -1;
        for (int i = 0; i < result.size(); ++i) {
            if (result.at(i).id == item.id) {
                existingIndex = i;
                break;
            }
        }
        if (existingIndex >= 0) {
            FlashcardItem merged = item;
            if (merged.filePath.trimmed().isEmpty()) {
                merged.filePath = result.at(existingIndex).filePath;
                merged.line = result.at(existingIndex).line;
            }
            result[existingIndex] = merged;
            continue;
        }
        bool duplicateContent = false;
        for (const FlashcardItem& existing : result) {
            if (existing.question == item.question && existing.answer == item.answer) {
                duplicateContent = true;
                break;
            }
        }
        if (!duplicateContent) {
            result.append(item);
        }
    }
    return result;
}

QByteArray FlashcardStore::exportCsv(const QVector<FlashcardItem>& cards,
                                     const QString& deckTitle)
{
    const QString effectiveDeck = deckTitle.trimmed().isEmpty()
        ? QStringLiteral("全部卡片")
        : deckTitle.trimmed();
    QString payload;
    payload += QStringLiteral("front,back,tags,deck,source,id\r\n");
    for (const FlashcardItem& card : cards) {
        const QStringList tags = normalizedCardTags(card.tags);
        QStringList fields;
        fields << card.question;
        fields << card.answer;
        fields << tags.join(QLatin1Char(';'));
        fields << effectiveDeck;
        fields << card.filePath;
        fields << card.id;
        for (int i = 0; i < fields.size(); ++i) {
            fields[i] = csvEscapeField(fields[i]);
        }
        payload += fields.join(QLatin1Char(','));
        payload += QStringLiteral("\r\n");
    }
    QByteArray bytes = QByteArray::fromHex("EFBBBF");
    bytes.append(payload.toUtf8());
    return bytes;
}

bool FlashcardStore::exportCsvToFile(const QString& filePath,
                                     const QVector<FlashcardItem>& cards,
                                     const QString& deckTitle,
                                     QString* error) const
{
    const auto fail = [error](const QString& message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (filePath.trimmed().isEmpty()) {
        return fail(QStringLiteral("CSV 文件路径为空"));
    }
    const QString parentDir = QFileInfo(filePath).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return fail(QStringLiteral("无法创建 CSV 输出目录：%1").arg(parentDir));
    }
    const QByteArray payload = exportCsv(cards, deckTitle);
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QStringLiteral("无法写入 CSV 文件：%1").arg(file.errorString()));
    }
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("写入 CSV 文件失败：%1").arg(file.errorString()));
    }
    if (!file.commit()) {
        return fail(QStringLiteral("提交 CSV 文件失败：%1").arg(file.errorString()));
    }
    if (error) {
        error->clear();
    }
    return true;
}

FlashcardCsvImportResult FlashcardStore::importCsv(const QByteArray& data,
                                                   const QVector<FlashcardItem>& existing,
                                                   CsvDuplicatePolicy policy)
{
    FlashcardCsvImportResult result;
    const auto failFile = [&result](const QString& message) {
        result.ok = false;
        result.error = message;
        result.mergedCards.clear();
        result.changedCards.clear();
        return result;
    };

    QByteArray bytes = data;
    if (bytes.startsWith(QByteArray::fromHex("EFBBBF"))) {
        bytes.remove(0, 3);
    }
    if (bytes.trimmed().isEmpty()) {
        return failFile(QStringLiteral("CSV 文件为空"));
    }
    QString text = QString::fromUtf8(bytes);
    if (text.startsWith(QChar(0xFEFF))) {
        text.remove(0, 1);
    }
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    QVector<CsvRecord> records;
    QString parseError;
    if (!parseCsvRecords(text, &records, &parseError)) {
        return failFile(parseError.isEmpty() ? QStringLiteral("CSV 格式错误") : parseError);
    }
    if (records.isEmpty()) {
        return failFile(QStringLiteral("CSV 文件为空"));
    }

    // 识别表头（大小写不敏感）；无表头时按默认列序 front,back,tags,deck,source,id
    int frontIdx = 0;
    int backIdx = 1;
    int tagsIdx = 2;
    int sourceIdx = 4;
    int idIdx = 5;
    int startRow = 0;
    {
        const CsvRecord& first = records.first();
        const auto lowerField = [&first](int index) {
            return index < first.fields.size()
                ? first.fields.at(index).trimmed().toLower()
                : QString();
        };
        bool looksLikeHeader = false;
        for (int i = 0; i < first.fields.size(); ++i) {
            const QString name = lowerField(i);
            if (name == QStringLiteral("front") || name == QStringLiteral("question")
                || name == QStringLiteral("back") || name == QStringLiteral("answer")) {
                looksLikeHeader = true;
                break;
            }
        }
        if (looksLikeHeader) {
            frontIdx = -1;
            backIdx = -1;
            tagsIdx = -1;
            sourceIdx = -1;
            idIdx = -1;
            for (int i = 0; i < first.fields.size(); ++i) {
                const QString name = lowerField(i);
                if (name == QStringLiteral("front") || name == QStringLiteral("question")) {
                    if (frontIdx < 0) {
                        frontIdx = i;
                    }
                } else if (name == QStringLiteral("back") || name == QStringLiteral("answer")) {
                    if (backIdx < 0) {
                        backIdx = i;
                    }
                } else if (name == QStringLiteral("tags")) {
                    if (tagsIdx < 0) {
                        tagsIdx = i;
                    }
                } else if (name == QStringLiteral("source")
                           || name == QStringLiteral("sourcepath")
                           || name == QStringLiteral("file")) {
                    if (sourceIdx < 0) {
                        sourceIdx = i;
                    }
                } else if (name == QStringLiteral("id")) {
                    if (idIdx < 0) {
                        idIdx = i;
                    }
                }
            }
            if (frontIdx < 0 || backIdx < 0) {
                return failFile(QStringLiteral("CSV 表头缺少 front 或 back 列"));
            }
            startRow = 1;
        }
    }

    QVector<FlashcardItem> merged = existing;
    QVector<FlashcardItem> changed;
    QSet<QString> knownIds;
    for (const FlashcardItem& item : merged) {
        if (!item.id.isEmpty()) {
            knownIds.insert(item.id);
        }
    }

    const auto recordChanged = [&changed](const FlashcardItem& item) {
        for (int i = 0; i < changed.size(); ++i) {
            if (changed.at(i).id == item.id) {
                changed[i] = item;
                return;
            }
        }
        changed.append(item);
    };

    const auto fieldAt = [](const CsvRecord& record, int index) {
        if (index < 0 || index >= record.fields.size()) {
            return QString();
        }
        return record.fields.at(index);
    };

    for (int row = startRow; row < records.size(); ++row) {
        const CsvRecord& record = records.at(row);
        const QString front = fieldAt(record, frontIdx).trimmed();
        const QString back = fieldAt(record, backIdx).trimmed();
        if (front.isEmpty() || back.isEmpty()) {
            ++result.invalidRows;
            result.errors.append(
                QStringLiteral("第 %1 行：front 和 back 不能为空").arg(record.line));
            continue;
        }
        const QStringList tags = parseCsvTags(fieldAt(record, tagsIdx));
        const QString source = fieldAt(record, sourceIdx).trimmed();
        const QString rawId = fieldAt(record, idIdx).trimmed();

        int matchIndex = -1;
        if (!rawId.isEmpty()) {
            for (int i = 0; i < merged.size(); ++i) {
                if (merged.at(i).id == rawId) {
                    matchIndex = i;
                    break;
                }
            }
        }
        if (matchIndex < 0) {
            for (int i = 0; i < merged.size(); ++i) {
                if (merged.at(i).question == front && merged.at(i).answer == back) {
                    matchIndex = i;
                    break;
                }
            }
        }

        if (matchIndex >= 0) {
            if (policy == CsvDuplicatePolicy::Skip) {
                ++result.skippedDuplicates;
                continue;
            }
            FlashcardItem updated = merged.at(matchIndex);
            updated.question = front;
            updated.answer = back;
            updated.tags = tags;
            if (!source.isEmpty()) {
                updated.filePath = source;
                updated.line = 0;
            }
            merged[matchIndex] = updated;
            recordChanged(updated);
            ++result.overwritten;
            continue;
        }

        FlashcardItem item;
        if (!rawId.isEmpty()) {
            item.id = rawId;
        } else {
            QString candidate = generatedCsvCardId(front, back);
            int suffix = 2;
            while (knownIds.contains(candidate)) {
                candidate = generatedCsvCardId(front, back) + QStringLiteral("-") + QString::number(suffix);
                ++suffix;
            }
            item.id = candidate;
        }
        item.question = front;
        item.answer = back;
        item.tags = tags;
        item.filePath = source;
        item.line = 0;
        knownIds.insert(item.id);
        merged.append(item);
        recordChanged(item);
        ++result.imported;
    }

    result.ok = true;
    result.mergedCards = merged;
    result.changedCards = changed;
    result.error.clear();
    return result;
}

FlashcardCsvImportResult FlashcardStore::importCsvFile(const QString& filePath,
                                                       const QVector<FlashcardItem>& existing,
                                                       CsvDuplicatePolicy policy)
{
    FlashcardCsvImportResult failed;
    const QString path = filePath.trimmed();
    if (path.isEmpty()) {
        failed.ok = false;
        failed.error = QStringLiteral("CSV 文件路径为空");
        return failed;
    }
    QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        failed.ok = false;
        failed.error = QStringLiteral("CSV 文件不存在：%1").arg(path);
        return failed;
    }
    if (info.size() > kMaxCsvBytes) {
        failed.ok = false;
        failed.error = QStringLiteral("CSV 文件超过大小上限（10 MB）");
        return failed;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        failed.ok = false;
        failed.error = QStringLiteral("无法读取 CSV 文件：%1").arg(file.errorString());
        return failed;
    }
    const QByteArray bytes = file.readAll();
    file.close();
    return importCsv(bytes, existing, policy);
}

int FlashcardStore::heatmapLevelForCount(int count)
{
    if (count <= 0) {
        return 0;
    }
    if (count < 5) {
        return 1;
    }
    if (count < 10) {
        return 2;
    }
    if (count < 20) {
        return 3;
    }
    return 4;
}

} // namespace qingmo
