// QingMo - 闪卡间隔重复调度与复习对话框单元测试（offscreen）
#include "knowledge/flashcardstore.h"
#include "theme.h"
#include "ui/flashcarddialog.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHelpEvent>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolTip>
#include <QtTest>

#include <cmath>
#include <memory>

using namespace qingmo;

namespace {

const double kMsPerDay = 86400000.0;
const qint64 kBaseNow = 1700000000000LL;

qint64 abs64(qint64 value)
{
    return value < 0 ? -value : value;
}

bool writeRawFile(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const bool ok = file.write(data) == data.size();
    file.close();
    return ok;
}

QVector<FlashcardItem> makeDialogCards()
{
    QVector<FlashcardItem> cards;
    auto add = [&cards](const QString& id,
                        const QString& question,
                        const QString& answer,
                        int line) {
        FlashcardItem item;
        item.id = id;
        item.filePath = QStringLiteral("/tmp/qingmo-notes/") + id + QStringLiteral(".md");
        item.question = question;
        item.answer = answer;
        item.line = line;
        cards.append(item);
    };
    add(QStringLiteral("card-1"),
        QStringLiteral("问题一：什么是间隔重复？"),
        QStringLiteral("答案一：按遗忘曲线安排复习间隔。"),
        3);
    add(QStringLiteral("card-2"),
        QStringLiteral("问题二：Qt 使用哪个许可证？"),
        QStringLiteral("答案二：LGPL / 商业许可。"),
        8);
    add(QStringLiteral("card-3"),
        QStringLiteral("问题三：QSaveFile 的作用？"),
        QStringLiteral("答案三：原子写入文件，避免半写损坏。"),
        12);
    return cards;
}

FlashcardItem makeItem(const QString& id)
{
    FlashcardItem item;
    item.id = id;
    item.question = id;
    item.answer = id;
    return item;
}

} // namespace

class TestFlashcards : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void storeLoadMissingAndCorrupt();
    void storeFirstReviewGrades();
    void storeGoodIntervalGrowsByEase();
    void storeAgainLapsesAndEase();
    void storeSaveLoadRoundTrip();
    void storeDueItemsFilterAndOrder();
    void storeResetCardAndResetAll();

    void dialogReviewFlow();
    void dialogNoDueShowsFinished();
    void dialogNullStoreFallback();
    void dialogKeyboardShortcuts();

    void deckBuildAndFilter();
    void storeDailyLimitsAndReviewLog();
    void storeCsvRoundTripAndErrors();
    void storeLegacyMigrationAndImportedCards();
    void heatmapWidgetDataAndRendering();
    void dialogDeckSelectorAndLimits();
    void dialogCsvImportExportAndScroll();
    void dialogThemesAndScreenshot();

private:
    std::unique_ptr<QTemporaryDir> m_configDir;
};

void TestFlashcards::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    m_configDir.reset(new QTemporaryDir());
    QVERIFY(m_configDir->isValid());
    qputenv("XDG_CONFIG_HOME", m_configDir->path().toUtf8());
}

void TestFlashcards::storeLoadMissingAndCorrupt()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    // 文件不存在：返回 false 且保持空状态
    const QString missingPath = temp.filePath(QStringLiteral("missing/flashcards.json"));
    FlashcardStore missingStore(missingPath);
    QCOMPARE(missingStore.filePath(), missingPath);
    QVERIFY(!missingStore.load());
    QVERIFY(missingStore.states().isEmpty());
    QCOMPARE(missingStore.stateFor(QStringLiteral("new-card")).reviews, 0);
    QVERIFY(missingStore.isDue(QStringLiteral("new-card"), kBaseNow));

    // 非法 JSON
    const QString brokenPath = temp.filePath(QStringLiteral("broken.json"));
    QVERIFY(writeRawFile(brokenPath, "{not valid json"));
    FlashcardStore brokenStore(brokenPath);
    QVERIFY(!brokenStore.load());
    QVERIFY(brokenStore.states().isEmpty());

    // 损坏文件加载失败时应清空已有内存状态
    const QString corruptPath = temp.filePath(QStringLiteral("will-corrupt.json"));
    FlashcardStore clearStore(corruptPath);
    clearStore.recordReview(QStringLiteral("card-1"), FlashcardStore::GradeGood, kBaseNow);
    QVERIFY(!clearStore.states().isEmpty());
    QVERIFY(writeRawFile(corruptPath, "{\"version\":1,\"cards\":[]}"));
    QVERIFY(!clearStore.load());
    QVERIFY(clearStore.states().isEmpty());

    // 版本不符
    const QString wrongVersionPath = temp.filePath(QStringLiteral("wrong-version.json"));
    QVERIFY(writeRawFile(wrongVersionPath, "{\"version\":2,\"cards\":{}}"));
    FlashcardStore wrongVersionStore(wrongVersionPath);
    QVERIFY(!wrongVersionStore.load());
    QVERIFY(wrongVersionStore.states().isEmpty());

    // 卡片字段类型非法
    const QString badCardPath = temp.filePath(QStringLiteral("bad-card.json"));
    QVERIFY(writeRawFile(
        badCardPath,
        "{\"version\":1,\"cards\":{\"c1\":{\"dueMs\":\"bad\",\"intervalDays\":1,"
        "\"ease\":2.5,\"reviews\":1,\"lapses\":0}}}"));
    FlashcardStore badCardStore(badCardPath);
    QVERIFY(!badCardStore.load());
    QVERIFY(badCardStore.states().isEmpty());

    // 合法的空状态文件应加载成功
    const QString emptyPath = temp.filePath(QStringLiteral("empty.json"));
    QVERIFY(writeRawFile(emptyPath, "{\"version\":1,\"cards\":{}}"));
    FlashcardStore emptyStore(emptyPath);
    QVERIFY(emptyStore.load());
    QVERIFY(emptyStore.states().isEmpty());
}

void TestFlashcards::storeFirstReviewGrades()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));

    const qint64 now = kBaseNow;
    const qint64 tolMs = 60000; // 容差 1 分钟
    const qint64 dayMs = static_cast<qint64>(kMsPerDay);

    // 新卡 Again：约 10 分钟，ease 降低
    store.recordReview(QStringLiteral("again"), FlashcardStore::GradeAgain, now);
    FlashcardState state = store.stateFor(QStringLiteral("again"));
    QCOMPARE(state.id, QStringLiteral("again"));
    QCOMPARE(state.reviews, 1);
    QCOMPARE(state.lapses, 0);
    QVERIFY(std::fabs(state.intervalDays - 0.007) < 1e-9);
    QVERIFY(abs64(state.dueMs - (now + 10 * 60 * 1000)) <= tolMs);
    QVERIFY(std::fabs(state.ease - 2.3) < 1e-9);
    QVERIFY(!store.isDue(QStringLiteral("again"), now));

    // 新卡 Hard：1 天
    store.recordReview(QStringLiteral("hard"), FlashcardStore::GradeHard, now);
    state = store.stateFor(QStringLiteral("hard"));
    QCOMPARE(state.reviews, 1);
    QCOMPARE(state.lapses, 0);
    QVERIFY(std::fabs(state.intervalDays - 1.0) < 1e-9);
    QVERIFY(abs64(state.dueMs - (now + dayMs)) <= tolMs);
    QVERIFY(std::fabs(state.ease - 2.5) < 1e-9);

    // 新卡 Good：1 天
    store.recordReview(QStringLiteral("good"), FlashcardStore::GradeGood, now);
    state = store.stateFor(QStringLiteral("good"));
    QCOMPARE(state.reviews, 1);
    QCOMPARE(state.lapses, 0);
    QVERIFY(std::fabs(state.intervalDays - 1.0) < 1e-9);
    QVERIFY(abs64(state.dueMs - (now + dayMs)) <= tolMs);
    QVERIFY(std::fabs(state.ease - 2.5) < 1e-9);

    // 新卡 Easy：4 天
    store.recordReview(QStringLiteral("easy"), FlashcardStore::GradeEasy, now);
    state = store.stateFor(QStringLiteral("easy"));
    QCOMPARE(state.reviews, 1);
    QCOMPARE(state.lapses, 0);
    QVERIFY(std::fabs(state.intervalDays - 4.0) < 1e-9);
    QVERIFY(abs64(state.dueMs - (now + 4 * dayMs)) <= tolMs);
    QVERIFY(std::fabs(state.ease - 2.5) < 1e-9);
}

void TestFlashcards::storeGoodIntervalGrowsByEase()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));

    const qint64 dayMs = static_cast<qint64>(kMsPerDay);
    const qint64 now = kBaseNow;

    store.recordReview(QStringLiteral("card"), FlashcardStore::GradeGood, now);
    FlashcardState state = store.stateFor(QStringLiteral("card"));
    QVERIFY(std::fabs(state.intervalDays - 1.0) < 1e-9);
    QCOMPARE(state.reviews, 1);
    QVERIFY(abs64(state.dueMs - (now + dayMs)) <= 5);

    // 第二次 Good：1 * ease(2.5) = 2.5 天
    store.recordReview(QStringLiteral("card"), FlashcardStore::GradeGood, now + dayMs);
    state = store.stateFor(QStringLiteral("card"));
    QVERIFY(std::fabs(state.intervalDays - 2.5) < 1e-9);
    QCOMPARE(state.reviews, 2);
    QVERIFY(abs64(state.dueMs - (now + dayMs + static_cast<qint64>(2.5 * kMsPerDay))) <= 5);

    // 第三次 Good：2.5 * ease(2.5) = 6.25 天
    store.recordReview(QStringLiteral("card"), FlashcardStore::GradeGood, now + 4 * dayMs);
    state = store.stateFor(QStringLiteral("card"));
    QVERIFY(std::fabs(state.intervalDays - 6.25) < 1e-9);
    QCOMPARE(state.reviews, 3);
    QVERIFY(std::fabs(state.ease - 2.5) < 1e-9);
    QVERIFY(abs64(state.dueMs - (now + 4 * dayMs + static_cast<qint64>(6.25 * kMsPerDay))) <= 5);
}

void TestFlashcards::storeAgainLapsesAndEase()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));

    const qint64 dayMs = static_cast<qint64>(kMsPerDay);
    const qint64 now = kBaseNow;

    store.recordReview(QStringLiteral("card"), FlashcardStore::GradeGood, now);
    store.recordReview(QStringLiteral("card"), FlashcardStore::GradeEasy, now + dayMs);
    FlashcardState before = store.stateFor(QStringLiteral("card"));
    QCOMPARE(before.reviews, 2);
    QCOMPARE(before.lapses, 0);
    QVERIFY(std::fabs(before.ease - 2.65) < 1e-9);
    QVERIFY(std::fabs(before.intervalDays - 3.445) < 1e-9);

    const qint64 againNow = now + 3 * dayMs;
    store.recordReview(QStringLiteral("card"), FlashcardStore::GradeAgain, againNow);
    FlashcardState state = store.stateFor(QStringLiteral("card"));
    QCOMPARE(state.reviews, 3);
    QCOMPARE(state.lapses, 1);
    const double expectedInterval = qMax(0.007, before.intervalDays * 0.2);
    QVERIFY(std::fabs(state.intervalDays - expectedInterval) < 1e-9);
    QVERIFY(std::fabs(state.ease - 2.45) < 1e-9);
    QVERIFY(abs64(state.dueMs
                   - (againNow + static_cast<qint64>(expectedInterval * kMsPerDay))) <= 5);

    // 已有卡 Hard：间隔 *1.2，ease -0.15（下限 1.3）
    store.recordReview(QStringLiteral("hard-card"), FlashcardStore::GradeGood, now);
    store.recordReview(QStringLiteral("hard-card"), FlashcardStore::GradeHard, now + dayMs);
    state = store.stateFor(QStringLiteral("hard-card"));
    QCOMPARE(state.reviews, 2);
    QVERIFY(std::fabs(state.intervalDays - 1.2) < 1e-9);
    QVERIFY(std::fabs(state.ease - 2.35) < 1e-9);

    // 连续 Again 时 ease 不低于 1.3，lapses 持续累计
    FlashcardStore floorStore(temp.filePath(QStringLiteral("floor.json")));
    floorStore.recordReview(QStringLiteral("again-floor"), FlashcardStore::GradeGood, now);
    for (int i = 1; i <= 20; ++i) {
        floorStore.recordReview(QStringLiteral("again-floor"),
                                FlashcardStore::GradeAgain,
                                now + i * dayMs);
    }
    state = floorStore.stateFor(QStringLiteral("again-floor"));
    QCOMPARE(state.reviews, 21);
    QCOMPARE(state.lapses, 20);
    QVERIFY(std::fabs(state.ease - 1.3) < 1e-9);
    QVERIFY(state.intervalDays >= 0.007 - 1e-9);
}

void TestFlashcards::storeSaveLoadRoundTrip()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("nested/config/flashcards.json"));
    FlashcardStore store(path);
    const qint64 now = kBaseNow;
    const qint64 dayMs = static_cast<qint64>(kMsPerDay);

    store.recordReview(QStringLiteral("card-a"), FlashcardStore::GradeGood, now);
    store.recordReview(QStringLiteral("card-b"), FlashcardStore::GradeEasy, now);
    store.recordReview(QStringLiteral("card-b"), FlashcardStore::GradeHard, now + 5 * dayMs);
    const QHash<QString, FlashcardState> before = store.states();
    QCOMPARE(before.size(), 2);

    QVERIFY(store.save());
    QVERIFY(QFileInfo::exists(path));

    // 检查磁盘 JSON 结构
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    file.close();
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    const QJsonObject cards = root.value(QStringLiteral("cards")).toObject();
    QCOMPARE(cards.size(), 2);
    QVERIFY(cards.contains(QStringLiteral("card-a")));
    QVERIFY(cards.contains(QStringLiteral("card-b")));
    const QJsonObject cardA = cards.value(QStringLiteral("card-a")).toObject();
    const QStringList fields = {QStringLiteral("dueMs"),
                                QStringLiteral("intervalDays"),
                                QStringLiteral("ease"),
                                QStringLiteral("reviews"),
                                QStringLiteral("lapses")};
    for (const QString& field : fields) {
        QVERIFY2(cardA.contains(field), qPrintable(field));
    }

    // 重新加载并逐字段比对
    FlashcardStore loaded(path);
    QVERIFY(loaded.load());
    const QHash<QString, FlashcardState> after = loaded.states();
    QCOMPARE(after.size(), before.size());
    for (auto it = before.constBegin(); it != before.constEnd(); ++it) {
        QVERIFY(after.contains(it.key()));
        const FlashcardState& expected = it.value();
        const FlashcardState actual = after.value(it.key());
        QCOMPARE(actual.id, expected.id);
        QCOMPARE(actual.dueMs, expected.dueMs);
        QVERIFY(std::fabs(actual.intervalDays - expected.intervalDays) < 1e-9);
        QVERIFY(std::fabs(actual.ease - expected.ease) < 1e-9);
        QCOMPARE(actual.reviews, expected.reviews);
        QCOMPARE(actual.lapses, expected.lapses);
    }
}

void TestFlashcards::storeDueItemsFilterAndOrder()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));

    const qint64 now = kBaseNow;
    const qint64 dayMs = static_cast<qint64>(kMsPerDay);
    store.recordReview(QStringLiteral("old"), FlashcardStore::GradeGood, now - 2 * dayMs);
    store.recordReview(QStringLiteral("future"), FlashcardStore::GradeGood, now);
    store.recordReview(QStringLiteral("again"), FlashcardStore::GradeAgain, now);
    // new 无记录，按新卡始终到期

    const QVector<FlashcardItem> cards = {makeItem(QStringLiteral("future")),
                                          makeItem(QStringLiteral("new")),
                                          makeItem(QStringLiteral("old")),
                                          makeItem(QStringLiteral("again"))};

    QVERIFY(store.isDue(QStringLiteral("new"), now));
    QVERIFY(store.isDue(QStringLiteral("old"), now));
    QVERIFY(!store.isDue(QStringLiteral("future"), now));
    QVERIFY(!store.isDue(QStringLiteral("again"), now));

    QCOMPARE(store.dueCount(cards, now), 2);
    const QVector<FlashcardItem> due = store.dueItems(cards, now);
    QCOMPARE(due.size(), 2);
    QCOMPARE(due.at(0).id, QStringLiteral("new"));
    QCOMPARE(due.at(1).id, QStringLiteral("old"));

    // 11 分钟后 Again 卡到期（约 10 分钟，容差 1 分钟）
    const QVector<FlashcardItem> dueAfter11Min = store.dueItems(cards, now + 11 * 60 * 1000);
    QCOMPARE(dueAfter11Min.size(), 3);
    QCOMPARE(dueAfter11Min.at(0).id, QStringLiteral("new"));
    QCOMPARE(dueAfter11Min.at(1).id, QStringLiteral("old"));
    QCOMPARE(dueAfter11Min.at(2).id, QStringLiteral("again"));

    // 1 天后全部到期
    const QVector<FlashcardItem> dueNextDay = store.dueItems(cards, now + dayMs + 1000);
    QCOMPARE(dueNextDay.size(), 4);
    QCOMPARE(dueNextDay.at(0).id, QStringLiteral("future"));
    QCOMPARE(dueNextDay.at(1).id, QStringLiteral("new"));
    QCOMPARE(dueNextDay.at(2).id, QStringLiteral("old"));
    QCOMPARE(dueNextDay.at(3).id, QStringLiteral("again"));

    // 默认 nowMs=-1 按当前时间，新卡仍然到期
    const QVector<FlashcardItem> newOnly = {makeItem(QStringLiteral("new"))};
    QCOMPARE(store.dueCount(newOnly), 1);
    QCOMPARE(store.dueItems(newOnly).size(), 1);
}

void TestFlashcards::storeResetCardAndResetAll()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));

    const qint64 now = kBaseNow;
    store.recordReview(QStringLiteral("a"), FlashcardStore::GradeGood, now);
    store.recordReview(QStringLiteral("b"), FlashcardStore::GradeEasy, now);
    QCOMPARE(store.states().size(), 2);
    QVERIFY(!store.isDue(QStringLiteral("a"), now));

    store.resetCard(QStringLiteral("a"));
    QCOMPARE(store.states().size(), 1);
    QVERIFY(!store.states().contains(QStringLiteral("a")));
    QVERIFY(store.isDue(QStringLiteral("a"), now));
    const FlashcardState state = store.stateFor(QStringLiteral("a"));
    QCOMPARE(state.id, QStringLiteral("a"));
    QCOMPARE(state.dueMs, qint64(0));
    QVERIFY(std::fabs(state.intervalDays) < 1e-9);
    QVERIFY(std::fabs(state.ease - 2.5) < 1e-9);
    QCOMPARE(state.reviews, 0);
    QCOMPARE(state.lapses, 0);

    store.resetCard(QStringLiteral("missing"));
    QCOMPARE(store.states().size(), 1);

    store.resetAll();
    QVERIFY(store.states().isEmpty());
    QVERIFY(store.isDue(QStringLiteral("b"), now));
}

void TestFlashcards::dialogReviewFlow()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("flashcards.json"));
    FlashcardStore store(path);
    const QVector<FlashcardItem> cards = makeDialogCards();
    QCOMPARE(cards.size(), 3);

    FlashcardDialog dialog(cards, &store);
    QCOMPARE(dialog.objectName(), QStringLiteral("FlashcardDialog"));
    QCOMPARE(dialog.width(), 620);
    QCOMPARE(dialog.height(), 460);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
    auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
    auto* answer = dialog.findChild<QLabel*>(QStringLiteral("FlashcardAnswerLabel"));
    auto* finished = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
    auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
    auto* again = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardAgainButton"));
    auto* hard = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardHardButton"));
    auto* good = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
    auto* easy = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardEasyButton"));
    QVERIFY(progress != nullptr);
    QVERIFY(question != nullptr);
    QVERIFY(answer != nullptr);
    QVERIFY(finished != nullptr);
    QVERIFY(showAnswer != nullptr);
    QVERIFY(again != nullptr);
    QVERIFY(hard != nullptr);
    QVERIFY(good != nullptr);
    QVERIFY(easy != nullptr);

    QCOMPARE(again->text(), QStringLiteral("忘记"));
    QCOMPARE(hard->text(), QStringLiteral("困难"));
    QCOMPARE(good->text(), QStringLiteral("一般"));
    QCOMPARE(easy->text(), QStringLiteral("简单"));
    QCOMPARE(showAnswer->text(), QStringLiteral("显示答案"));
    QVERIFY(question->wordWrap());
    QVERIFY(answer->wordWrap());

    dialog.startReview();
    QCOMPARE(progress->text(), QStringLiteral("待复习 3 张"));
    QCOMPARE(question->text(), cards.at(0).question);
    QCOMPARE(answer->text(), cards.at(0).answer);
    QVERIFY(!answer->isVisible());
    QVERIFY(!again->isEnabled());
    QVERIFY(!hard->isEnabled());
    QVERIFY(!good->isEnabled());
    QVERIFY(!easy->isEnabled());
    QVERIFY(showAnswer->isVisible());
    QVERIFY(showAnswer->isEnabled());
    QCOMPARE(dialog.reviewedCount(), 0);
    QVERIFY(!finished->isVisible());

    QSignalSpy statusSpy(&dialog, &FlashcardDialog::statusMessage);

    // 显示答案：答案出现，评分按钮启用
    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QVERIFY(answer->isVisible());
    QVERIFY(again->isEnabled());
    QVERIFY(hard->isEnabled());
    QVERIFY(good->isEnabled());
    QVERIFY(easy->isEnabled());
    QVERIFY(!showAnswer->isVisible());

    // 点击「一般」：计数+1、进度变化、切下一张、状态持久化
    QTest::mouseClick(good, Qt::LeftButton);
    QCOMPARE(dialog.reviewedCount(), 1);
    QCOMPARE(statusSpy.count(), 1);
    QVERIFY(!statusSpy.at(0).at(0).toString().isEmpty());
    QCOMPARE(progress->text(), QStringLiteral("待复习 2 张"));
    QCOMPARE(question->text(), cards.at(1).question);
    QCOMPARE(answer->text(), cards.at(1).answer);
    QVERIFY(!answer->isVisible());
    QVERIFY(!good->isEnabled());
    QVERIFY(showAnswer->isVisible());
    QVERIFY(showAnswer->isEnabled());

    FlashcardStore persisted(path);
    QVERIFY(persisted.load());
    QCOMPARE(persisted.stateFor(cards.at(0).id).reviews, 1);
    QCOMPARE(persisted.stateFor(cards.at(0).id).lapses, 0);
    QVERIFY(std::fabs(persisted.stateFor(cards.at(0).id).intervalDays - 1.0) < 1e-9);
    QVERIFY(!persisted.isDue(cards.at(0).id, QDateTime::currentMSecsSinceEpoch()));
    QVERIFY(!persisted.states().contains(cards.at(1).id));

    // 第二张用「一般」，第三张用「简单」，全部完成
    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QVERIFY(answer->isVisible());
    QTest::mouseClick(good, Qt::LeftButton);
    QCOMPARE(dialog.reviewedCount(), 2);
    QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
    QCOMPARE(question->text(), cards.at(2).question);
    QVERIFY(!answer->isVisible());

    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QVERIFY(answer->isVisible());
    QTest::mouseClick(easy, Qt::LeftButton);
    QCOMPARE(dialog.reviewedCount(), 3);
    QCOMPARE(statusSpy.count(), 3);
    QCOMPARE(progress->text(), QStringLiteral("待复习 0 张"));
    QVERIFY(finished->isVisible());
    QCOMPARE(finished->text(), QStringLiteral("今日复习完成"));
    QVERIFY(!question->isVisible());

    FlashcardStore persistedAll(path);
    QVERIFY(persistedAll.load());
    QCOMPARE(persistedAll.states().size(), 3);
    for (const FlashcardItem& item : cards) {
        QCOMPARE(persistedAll.stateFor(item.id).reviews, 1);
    }
    QVERIFY(std::fabs(persistedAll.stateFor(cards.at(2).id).intervalDays - 4.0) < 1e-9);

    // 重新开始复习：全部未到期，应直接进入完成页且计数清零
    dialog.startReview();
    QCOMPARE(dialog.reviewedCount(), 0);
    QCOMPARE(progress->text(), QStringLiteral("待复习 0 张"));
    QVERIFY(finished->isVisible());
}

void TestFlashcards::dialogNoDueShowsFinished()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));
    const QVector<FlashcardItem> cards = makeDialogCards();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const FlashcardItem& item : cards) {
        store.recordReview(item.id, FlashcardStore::GradeGood, now);
    }

    FlashcardDialog dialog(cards, &store);
    dialog.startReview();
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* finished = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
    auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
    auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
    QVERIFY(finished != nullptr);
    QVERIFY(progress != nullptr);
    QVERIFY(question != nullptr);
    QCOMPARE(progress->text(), QStringLiteral("待复习 0 张"));
    QVERIFY(finished->isVisible());
    QCOMPARE(finished->text(), QStringLiteral("今日复习完成"));
    QVERIFY(!question->isVisible());
    QCOMPARE(dialog.reviewedCount(), 0);

    // 空卡片列表也直接显示完成页
    FlashcardDialog emptyDialog(QVector<FlashcardItem>(), &store);
    emptyDialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&emptyDialog));
    auto* emptyFinished = emptyDialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
    QVERIFY(emptyFinished != nullptr);
    QVERIFY(emptyFinished->isVisible());
    QCOMPARE(emptyFinished->text(), QStringLiteral("今日复习完成"));
    QCOMPARE(emptyDialog.reviewedCount(), 0);
}

void TestFlashcards::dialogNullStoreFallback()
{
    FlashcardItem item;
    item.id = QStringLiteral("only");
    item.question = QStringLiteral("唯一问题");
    item.answer = QStringLiteral("唯一答案");
    const QVector<FlashcardItem> cards = {item};

    FlashcardDialog dialog(cards, nullptr);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
    auto* answer = dialog.findChild<QLabel*>(QStringLiteral("FlashcardAnswerLabel"));
    auto* easy = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardEasyButton"));
    QVERIFY(question != nullptr);
    QVERIFY(answer != nullptr);
    QVERIFY(easy != nullptr);
    QCOMPARE(question->text(), QStringLiteral("唯一问题"));
    QVERIFY(!answer->isVisible());

    // 点击问题区域也可显示答案
    QTest::mouseClick(question, Qt::LeftButton);
    QVERIFY(answer->isVisible());
    QVERIFY(easy->isEnabled());
    QTest::mouseClick(easy, Qt::LeftButton);
    QCOMPARE(dialog.reviewedCount(), 1);

    auto* finished = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
    QVERIFY(finished != nullptr);
    QVERIFY(finished->isVisible());
    QCOMPARE(finished->text(), QStringLiteral("今日复习完成"));
}

void TestFlashcards::dialogKeyboardShortcuts()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("flashcards.json"));
    FlashcardStore store(path);
    QVector<FlashcardItem> cards = makeDialogCards();
    FlashcardItem fourth;
    fourth.id = QStringLiteral("card-4");
    fourth.question = QStringLiteral("问题四：快捷键测试");
    fourth.answer = QStringLiteral("答案四：1/2/3/4");
    fourth.line = 20;
    cards.append(fourth);

    FlashcardDialog dialog(cards, &store);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
    auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
    auto* answer = dialog.findChild<QLabel*>(QStringLiteral("FlashcardAnswerLabel"));
    auto* finished = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
    QVERIFY(progress != nullptr);
    QVERIFY(question != nullptr);
    QVERIFY(answer != nullptr);
    QVERIFY(finished != nullptr);

    QCOMPARE(progress->text(), QStringLiteral("待复习 4 张"));
    QCOMPARE(question->text(), cards.at(0).question);

    // 答案显示前数字键不生效
    QTest::keyClick(&dialog, Qt::Key_3);
    QCOMPARE(dialog.reviewedCount(), 0);
    QVERIFY(!answer->isVisible());

    // 第 1 张：Space 显示答案，1 忘记
    QTest::keyClick(&dialog, Qt::Key_Space);
    QVERIFY(answer->isVisible());
    QTest::keyClick(&dialog, Qt::Key_1);
    QCOMPARE(dialog.reviewedCount(), 1);
    QCOMPARE(progress->text(), QStringLiteral("待复习 3 张"));
    QCOMPARE(question->text(), cards.at(1).question);
    QVERIFY(!answer->isVisible());

    // 第 2 张：Enter 显示答案，2 困难
    QTest::keyClick(&dialog, Qt::Key_Return);
    QVERIFY(answer->isVisible());
    QTest::keyClick(&dialog, Qt::Key_2);
    QCOMPARE(dialog.reviewedCount(), 2);
    QCOMPARE(progress->text(), QStringLiteral("待复习 2 张"));
    QCOMPARE(question->text(), cards.at(2).question);

    // 第 3 张：Space 显示答案，3 一般
    QTest::keyClick(&dialog, Qt::Key_Space);
    QVERIFY(answer->isVisible());
    QTest::keyClick(&dialog, Qt::Key_3);
    QCOMPARE(dialog.reviewedCount(), 3);
    QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
    QCOMPARE(question->text(), cards.at(3).question);

    // 第 4 张：Enter 显示答案，4 简单
    QTest::keyClick(&dialog, Qt::Key_Return);
    QVERIFY(answer->isVisible());
    QTest::keyClick(&dialog, Qt::Key_4);
    QCOMPARE(dialog.reviewedCount(), 4);
    QCOMPARE(progress->text(), QStringLiteral("待复习 0 张"));
    QVERIFY(finished->isVisible());
    QCOMPARE(finished->text(), QStringLiteral("今日复习完成"));

    FlashcardStore persisted(path);
    QVERIFY(persisted.load());
    QCOMPARE(persisted.stateFor(cards.at(0).id).reviews, 1);
    QCOMPARE(persisted.stateFor(cards.at(0).id).lapses, 0);
    QVERIFY(std::fabs(persisted.stateFor(cards.at(0).id).intervalDays - 0.007) < 1e-9);
    QVERIFY(std::fabs(persisted.stateFor(cards.at(1).id).intervalDays - 1.0) < 1e-9);
    QVERIFY(std::fabs(persisted.stateFor(cards.at(2).id).intervalDays - 1.0) < 1e-9);
    QVERIFY(std::fabs(persisted.stateFor(cards.at(3).id).intervalDays - 4.0) < 1e-9);

    // Esc 关闭对话框
    QVERIFY(dialog.isVisible());
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QTRY_VERIFY(!dialog.isVisible());
}

namespace {

FlashcardItem makeDeckCard(const QString& id,
                           const QString& filePath,
                           const QStringList& tags)
{
    FlashcardItem item;
    item.id = id;
    item.filePath = filePath;
    item.question = QStringLiteral("问题 ") + id;
    item.answer = QStringLiteral("答案 ") + id;
    item.tags = tags;
    return item;
}

const FlashcardDeck* findDeckById(const QVector<FlashcardDeck>& decks, const QString& id)
{
    for (const FlashcardDeck& deck : decks) {
        if (deck.id == id) {
            return &deck;
        }
    }
    return nullptr;
}

} // namespace

void TestFlashcards::deckBuildAndFilter()
{
    const QVector<FlashcardItem> cards = {
        makeDeckCard(QStringLiteral("c1"), QStringLiteral("/notes/a.md"),
                     QStringList{QStringLiteral("Qt"), QStringLiteral("cpp")}),
        makeDeckCard(QStringLiteral("c2"), QStringLiteral("/notes/a.md"),
                     QStringList{QStringLiteral("qt")}),
        makeDeckCard(QStringLiteral("c3"), QStringLiteral("/notes/sub/b.md"),
                     QStringList{QStringLiteral("知识库")}),
        makeDeckCard(QStringLiteral("c4"), QString(), QStringList()),
        makeDeckCard(QStringLiteral("c5"), QStringLiteral("/notes/sub/b.md"), QStringList())
    };

    const QVector<FlashcardDeck> decks = FlashcardStore::buildDecks(cards);
    QVERIFY(!decks.isEmpty());
    QCOMPARE(decks.first().id, QStringLiteral("all"));
    QCOMPARE(decks.first().title, QStringLiteral("全部卡片"));
    QCOMPARE(decks.first().kind, DeckKind::All);
    QCOMPARE(decks.first().cardCount, 5);

    const FlashcardDeck* qtDeck = findDeckById(decks, QStringLiteral("tag:qt"));
    QVERIFY(qtDeck != nullptr);
    QCOMPARE(qtDeck->kind, DeckKind::Tag);
    QCOMPARE(qtDeck->cardCount, 2);
    QCOMPARE(qtDeck->title, QStringLiteral("标签：Qt"));
    const FlashcardDeck* cppDeck = findDeckById(decks, QStringLiteral("tag:cpp"));
    QVERIFY(cppDeck != nullptr);
    QCOMPARE(cppDeck->cardCount, 1);
    const FlashcardDeck* kbDeck = findDeckById(decks, QStringLiteral("tag:知识库"));
    QVERIFY(kbDeck != nullptr);
    QCOMPARE(kbDeck->cardCount, 1);
    const FlashcardDeck* untaggedDeck = findDeckById(decks, QStringLiteral("untagged"));
    QVERIFY(untaggedDeck != nullptr);
    QCOMPARE(untaggedDeck->cardCount, 2);
    QCOMPARE(untaggedDeck->kind, DeckKind::Untagged);
    const FlashcardDeck* folderDeck = findDeckById(decks, QStringLiteral("folder:/notes"));
    QVERIFY(folderDeck != nullptr);
    QCOMPARE(folderDeck->cardCount, 2);
    QCOMPARE(folderDeck->title, QStringLiteral("notes"));
    QCOMPARE(folderDeck->kind, DeckKind::Folder);
    const FlashcardDeck* subDeck = findDeckById(decks, QStringLiteral("folder:/notes/sub"));
    QVERIFY(subDeck != nullptr);
    QCOMPARE(subDeck->cardCount, 2);
    QCOMPARE(subDeck->title, QStringLiteral("sub"));
    const FlashcardDeck* fileDeck = findDeckById(decks, QStringLiteral("file:/notes/a.md"));
    QVERIFY(fileDeck != nullptr);
    QCOMPARE(fileDeck->cardCount, 2);
    QCOMPARE(fileDeck->title, QStringLiteral("a.md"));
    QCOMPARE(fileDeck->kind, DeckKind::File);
    const FlashcardDeck* fileBDeck = findDeckById(decks, QStringLiteral("file:/notes/sub/b.md"));
    QVERIFY(fileBDeck != nullptr);
    QCOMPARE(fileBDeck->cardCount, 2);
    QCOMPARE(fileBDeck->title, QStringLiteral("b.md"));

    QVector<FlashcardItem> filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("all"));
    QCOMPARE(filtered.size(), 5);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c1"));
    QCOMPARE(filtered.at(4).id, QStringLiteral("c5"));

    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("tag:QT"));
    QCOMPARE(filtered.size(), 2);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c1"));
    QCOMPARE(filtered.at(1).id, QStringLiteral("c2"));

    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("tag:cpp"));
    QCOMPARE(filtered.size(), 1);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c1"));

    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("untagged"));
    QCOMPARE(filtered.size(), 2);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c4"));
    QCOMPARE(filtered.at(1).id, QStringLiteral("c5"));

    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("folder:/notes"));
    QCOMPARE(filtered.size(), 2);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c1"));
    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("folder:/notes/sub"));
    QCOMPARE(filtered.size(), 2);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c3"));
    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("file:/notes/sub/b.md"));
    QCOMPARE(filtered.size(), 2);
    QCOMPARE(filtered.at(0).id, QStringLiteral("c3"));
    QCOMPARE(filtered.at(1).id, QStringLiteral("c5"));

    // 未知/过期 ID 回退全部
    filtered = FlashcardStore::filterByDeck(cards, QStringLiteral("unknown"));
    QCOMPARE(filtered.size(), 5);
    filtered = FlashcardStore::filterByDeck(cards, QString());
    QCOMPARE(filtered.size(), 5);

    // 标签去 # 与大小写去重
    const QVector<FlashcardItem> hashCards = {
        makeDeckCard(QStringLiteral("h1"), QString(),
                     QStringList{QStringLiteral("#ABC"), QStringLiteral(" abc ")})
    };
    const QVector<FlashcardDeck> hashDecks = FlashcardStore::buildDecks(hashCards);
    const FlashcardDeck* abcDeck = findDeckById(hashDecks, QStringLiteral("tag:abc"));
    QVERIFY(abcDeck != nullptr);
    QCOMPARE(abcDeck->cardCount, 1);
    QVERIFY(findDeckById(hashDecks, QStringLiteral("untagged")) == nullptr);
}

void TestFlashcards::storeDailyLimitsAndReviewLog()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("flashcards.json"));
    FlashcardStore store(path);
    QCOMPARE(store.dailyNewLimit(), 20);
    QCOMPARE(store.dailyReviewLimit(), 100);

    store.setDailyLimits(7, 33);
    QCOMPARE(store.dailyNewLimit(), 7);
    QCOMPARE(store.dailyReviewLimit(), 33);
    store.setDailyLimits(-5, 99999);
    QCOMPARE(store.dailyNewLimit(), 0);
    QCOMPARE(store.dailyReviewLimit(), FlashcardStore::kMaxDailyLimit);
    store.setDailyLimits(7, 33);
    QVERIFY(store.save());

    FlashcardStore reloadedLimits(path);
    QVERIFY(reloadedLimits.load());
    QCOMPARE(reloadedLimits.dailyNewLimit(), 7);
    QCOMPARE(reloadedLimits.dailyReviewLimit(), 33);

    const qint64 day1 = QDateTime(QDate(2026, 12, 10), QTime(9, 0)).toMSecsSinceEpoch();
    const qint64 day2 = QDateTime(QDate(2026, 12, 11), QTime(9, 0)).toMSecsSinceEpoch();
    const qint64 dayMs = static_cast<qint64>(kMsPerDay);

    store.recordReview(QStringLiteral("c1"), FlashcardStore::GradeGood, day1);
    DailyReviewStats stats = store.dailyStatsFor(day1);
    QCOMPARE(stats.reviews, 1);
    QCOMPARE(stats.newCards, 1);
    QCOMPARE(stats.good, 1);
    QCOMPARE(stats.reviewCards(), 0);
    QCOMPARE(store.dailyStats(QStringLiteral("2026-12-10")).reviews, 1);

    store.recordReview(QStringLiteral("c1"), FlashcardStore::GradeAgain, day1 + 3600 * 1000);
    stats = store.dailyStatsFor(day1);
    QCOMPARE(stats.reviews, 2);
    QCOMPARE(stats.newCards, 1);
    QCOMPARE(stats.reviewCards(), 1);
    QCOMPARE(stats.again, 1);
    QCOMPARE(stats.good, 1);

    store.recordReview(QStringLiteral("c2"), FlashcardStore::GradeEasy, day2);
    stats = store.dailyStatsFor(day2);
    QCOMPARE(stats.reviews, 1);
    QCOMPARE(stats.newCards, 1);
    QCOMPARE(stats.easy, 1);

    const QVector<DailyReviewStats> recent = store.recentDailyStats(3, day2);
    QCOMPARE(recent.size(), 3);
    QCOMPARE(recent.at(0).reviews, 0);
    QCOMPARE(recent.at(1).reviews, 2);
    QCOMPARE(recent.at(1).newCards, 1);
    QCOMPARE(recent.at(2).reviews, 1);
    QCOMPARE(recent.at(2).easy, 1);
    QVERIFY(store.recentDailyStats(0, day2).isEmpty());
    QVERIFY(store.recentDailyStats(-3, day2).isEmpty());
    QCOMPARE(store.recentDailyStats(84, day2).size(), 84);

    // 重置单日
    store.resetDailyStats(FlashcardStore::dateKey(day1));
    QCOMPARE(store.dailyStatsFor(day1).reviews, 0);
    QCOMPARE(store.dailyStatsFor(day2).reviews, 1);
    QVERIFY(!store.reviewLog().contains(FlashcardStore::dateKey(day1)));
    QVERIFY(store.reviewLog().contains(FlashcardStore::dateKey(day2)));

    // 热力图等级阈值
    QCOMPARE(FlashcardStore::heatmapLevelForCount(0), 0);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(-1), 0);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(1), 1);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(4), 1);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(5), 2);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(9), 2);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(10), 3);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(19), 3);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(20), 4);
    QCOMPARE(FlashcardStore::heatmapLevelForCount(100), 4);

    // resetAll：清空状态/日志/导入卡，保留上限设置
    FlashcardItem imported;
    imported.id = QStringLiteral("imp");
    imported.question = QStringLiteral("Q");
    imported.answer = QStringLiteral("A");
    store.setImportedCards({imported});
    store.resetAll();
    QVERIFY(store.states().isEmpty());
    QVERIFY(store.reviewLog().isEmpty());
    QVERIFY(store.importedCards().isEmpty());
    QCOMPARE(store.dailyNewLimit(), 7);
    QCOMPARE(store.dailyReviewLimit(), 33);
    Q_UNUSED(dayMs);
}

void TestFlashcards::storeCsvRoundTripAndErrors()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    QVector<FlashcardItem> cards;
    FlashcardItem c1;
    c1.id = QStringLiteral("c-1");
    c1.question = QStringLiteral("问题，带逗号 \"引号\"");
    c1.answer = QStringLiteral("第一行\n第二行\n\n结尾");
    c1.tags = QStringList{QStringLiteral("Qt"), QStringLiteral("中文")};
    c1.filePath = QStringLiteral("/tmp/notes/a.md");
    cards.append(c1);

    FlashcardItem c2;
    c2.id = QStringLiteral("c-2");
    c2.question = QStringLiteral("Simple");
    c2.answer = QStringLiteral("plain");
    cards.append(c2);

    FlashcardItem c3;
    c3.id = QStringLiteral("csv-complex");
    c3.question = QStringLiteral("多行\n问题");
    c3.answer = QStringLiteral("回答 \"双引号\" 和,逗号");
    c3.tags = QStringList{QStringLiteral("#strip"), QStringLiteral("tag2")};
    c3.filePath = QStringLiteral("/tmp/notes/b.md");
    cards.append(c3);

    const QByteArray exported = FlashcardStore::exportCsv(cards, QStringLiteral("标签：Qt"));
    QVERIFY(exported.startsWith(QByteArray::fromHex("EFBBBF")));
    const QString text = QString::fromUtf8(exported.mid(3));
    QVERIFY(text.startsWith(QStringLiteral("front,back,tags,deck,source,id\r\n")));
    QVERIFY(text.contains(QStringLiteral("\"问题，带逗号 \"\"引号\"\"\"")));
    QVERIFY(text.contains(QStringLiteral("\"第一行\n第二行\n\n结尾\"")));
    QVERIFY(text.contains(QStringLiteral("标签：Qt")));
    QVERIFY(text.contains(QStringLiteral("Qt;中文")));

    FlashcardCsvImportResult result =
        FlashcardStore::importCsv(exported, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.imported, 3);
    QCOMPARE(result.overwritten, 0);
    QCOMPARE(result.skippedDuplicates, 0);
    QCOMPARE(result.invalidRows, 0);
    QVERIFY(result.errors.isEmpty());
    QCOMPARE(result.mergedCards.size(), 3);
    QCOMPARE(result.changedCards.size(), 3);
    QCOMPARE(result.mergedCards.at(0).id, QStringLiteral("c-1"));
    QCOMPARE(result.mergedCards.at(0).question, c1.question);
    QCOMPARE(result.mergedCards.at(0).answer, c1.answer);
    QCOMPARE(result.mergedCards.at(0).tags,
             QStringList({QStringLiteral("Qt"), QStringLiteral("中文")}));
    QCOMPARE(result.mergedCards.at(0).filePath, QStringLiteral("/tmp/notes/a.md"));
    QCOMPARE(result.mergedCards.at(1).id, QStringLiteral("c-2"));
    QCOMPARE(result.mergedCards.at(1).question, QStringLiteral("Simple"));
    QCOMPARE(result.mergedCards.at(2).tags,
             QStringList({QStringLiteral("strip"), QStringLiteral("tag2")}));
    QCOMPARE(result.mergedCards.at(2).answer, c3.answer);
    const QVector<FlashcardItem> roundTripCards = result.mergedCards;

    // 重复导入：Skip 全部跳过
    result = FlashcardStore::importCsv(exported, result.mergedCards, CsvDuplicatePolicy::Skip);
    QVERIFY(result.ok);
    QCOMPARE(result.imported, 0);
    QCOMPARE(result.skippedDuplicates, 3);
    QCOMPARE(result.mergedCards.size(), 3);

    // 手工 CSV：BOM + CRLF + 空行 + 多行引号字段 + 表头别名
    const QByteArray manual = QByteArray::fromHex("EFBBBF")
        + QByteArray("question,answer,tags,source,id\r\n"
                     "\r\n"
                     "\"Q1\",\"A1\nA1b\",\"t1;t2\",\"/src/a.md\",\"x1\"\r\n"
                     "\r\n"
                     "\"Q2\",\"A2\",\"\",\"\",\"\"\r\n");
    result = FlashcardStore::importCsv(manual, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.imported, 2);
    QCOMPARE(result.mergedCards.at(0).question, QStringLiteral("Q1"));
    QCOMPARE(result.mergedCards.at(0).answer, QStringLiteral("A1\nA1b"));
    QCOMPARE(result.mergedCards.at(0).tags,
             QStringList({QStringLiteral("t1"), QStringLiteral("t2")}));
    QCOMPARE(result.mergedCards.at(0).filePath, QStringLiteral("/src/a.md"));
    QCOMPARE(result.mergedCards.at(0).id, QStringLiteral("x1"));
    QVERIFY(result.mergedCards.at(1).id.startsWith(QStringLiteral("csv-")));

    // 无表头默认列序 front,back,tags,deck,source,id
    const QByteArray headerless =
        QByteArray("hello,world,t1;t2,全部卡片,/x.md,my-id\n"
                   "hello,world,t1;t2,全部卡片,/x.md,my-id\n");
    result = FlashcardStore::importCsv(headerless, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.imported, 1);
    QCOMPARE(result.skippedDuplicates, 1);
    QCOMPARE(result.mergedCards.size(), 1);
    QCOMPARE(result.mergedCards.at(0).id, QStringLiteral("my-id"));
    QCOMPARE(result.mergedCards.at(0).filePath, QStringLiteral("/x.md"));
    QCOMPARE(result.mergedCards.at(0).tags,
             QStringList({QStringLiteral("t1"), QStringLiteral("t2")}));

    // Overwrite：按 id 覆盖内容并保留 id
    const QByteArray overwriteData =
        QByteArray("front,back,tags,source,id\r\n"
                   "新问题,新答案,newtag,/new.md,c-1\r\n");
    result = FlashcardStore::importCsv(overwriteData, roundTripCards,
                                       CsvDuplicatePolicy::Overwrite);
    QVERIFY(result.ok);
    QCOMPARE(result.overwritten, 1);
    QCOMPARE(result.imported, 0);
    QCOMPARE(result.mergedCards.size(), 3);
    QCOMPARE(result.mergedCards.at(0).id, QStringLiteral("c-1"));
    QCOMPARE(result.mergedCards.at(0).question, QStringLiteral("新问题"));
    QCOMPARE(result.mergedCards.at(0).answer, QStringLiteral("新答案"));
    QCOMPARE(result.mergedCards.at(0).tags, QStringList({QStringLiteral("newtag")}));
    QCOMPARE(result.mergedCards.at(0).filePath, QStringLiteral("/new.md"));
    QCOMPARE(result.changedCards.size(), 1);

    // 无 id 时按 front+back 判重，Overwrite 更新标签并保留原 id
    QVector<FlashcardItem> existing;
    FlashcardItem ex;
    ex.id = QStringLiteral("keep-id");
    ex.question = QStringLiteral("Simple");
    ex.answer = QStringLiteral("plain");
    existing.append(ex);
    result = FlashcardStore::importCsv(
        QByteArray("front,back,tags\r\nSimple,plain,newtag\r\n"),
        existing,
        CsvDuplicatePolicy::Overwrite);
    QVERIFY(result.ok);
    QCOMPARE(result.overwritten, 1);
    QCOMPARE(result.mergedCards.size(), 1);
    QCOMPARE(result.mergedCards.at(0).id, QStringLiteral("keep-id"));
    QCOMPARE(result.mergedCards.at(0).tags, QStringList({QStringLiteral("newtag")}));

    // 无效行（空 front/back）带行号继续解析
    result = FlashcardStore::importCsv(
        QByteArray("front,back,tags\r\n,答案,t\r\n问题,,t\r\n有效,答案,t\r\n"),
        QVector<FlashcardItem>(),
        CsvDuplicatePolicy::Skip);
    QVERIFY(result.ok);
    QCOMPARE(result.imported, 1);
    QCOMPARE(result.invalidRows, 2);
    QCOMPARE(result.errors.size(), 2);
    QVERIFY(result.errors.at(0).contains(QStringLiteral("第 2 行")));
    QVERIFY(result.errors.at(1).contains(QStringLiteral("第 3 行")));
    QVERIFY(result.errors.at(0).contains(QStringLiteral("不能为空")));
    QCOMPARE(result.mergedCards.at(0).question, QStringLiteral("有效"));

    // 文件级错误
    result = FlashcardStore::importCsv(QByteArray(), QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("为空")));
    result = FlashcardStore::importCsv(QByteArray::fromHex("EFBBBF"), QVector<FlashcardItem>(),
                                       CsvDuplicatePolicy::Skip);
    QVERIFY(!result.ok);
    result = FlashcardStore::importCsv(QByteArray("front,back\r\n\"未闭合,答案\r\n"),
                                       QVector<FlashcardItem>(),
                                       CsvDuplicatePolicy::Skip);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("引号未闭合")));
    result = FlashcardStore::importCsv(QByteArray("front,tags\r\nQ,t\r\n"),
                                       QVector<FlashcardItem>(),
                                       CsvDuplicatePolicy::Skip);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("缺少 front 或 back")));

    // 文件读写
    FlashcardStore store(temp.filePath(QStringLiteral("store.json")));
    const QString outPath = temp.filePath(QStringLiteral("nested/out.csv"));
    QString error = QStringLiteral("旧错误");
    QVERIFY2(store.exportCsvToFile(outPath, cards, QStringLiteral("我的牌组"), &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QFile outFile(outPath);
    QVERIFY(outFile.open(QIODevice::ReadOnly));
    const QByteArray fileBytes = outFile.readAll();
    outFile.close();
    QVERIFY(fileBytes.startsWith(QByteArray::fromHex("EFBBBF")));
    QVERIFY(QString::fromUtf8(fileBytes.mid(3)).contains(QStringLiteral("我的牌组")));
    result = FlashcardStore::importCsvFile(outPath, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY(result.ok);
    QCOMPARE(result.imported, 3);

    error = QStringLiteral("旧错误");
    QVERIFY(!store.exportCsvToFile(QString(), cards, QString(), &error));
    QVERIFY(!error.isEmpty());
    result = FlashcardStore::importCsvFile(temp.filePath(QStringLiteral("missing.csv")),
                                           QVector<FlashcardItem>(),
                                           CsvDuplicatePolicy::Skip);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("不存在")));
}

void TestFlashcards::storeLegacyMigrationAndImportedCards()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString legacyPath = temp.filePath(QStringLiteral("legacy.json"));
    QVERIFY(writeRawFile(
        legacyPath,
        "{\"version\":1,\"cards\":{\"old\":{\"dueMs\":123456,\"intervalDays\":1.0,"
        "\"ease\":2.5,\"reviews\":1,\"lapses\":0}}}"));

    FlashcardStore legacy(legacyPath);
    QVERIFY(legacy.load());
    QCOMPARE(legacy.states().size(), 1);
    QCOMPARE(legacy.stateFor(QStringLiteral("old")).reviews, 1);
    QCOMPARE(legacy.dailyNewLimit(), 20);
    QCOMPARE(legacy.dailyReviewLimit(), 100);
    QVERIFY(legacy.reviewLog().isEmpty());
    QVERIFY(legacy.importedCards().isEmpty());

    const qint64 now = QDateTime(QDate(2026, 12, 12), QTime(10, 0)).toMSecsSinceEpoch();
    legacy.recordReview(QStringLiteral("new-card"), FlashcardStore::GradeGood, now);
    legacy.setDailyLimits(5, 50);
    FlashcardItem imported;
    imported.id = QStringLiteral("imp-1");
    imported.question = QStringLiteral("导入问题");
    imported.answer = QStringLiteral("导入答案");
    imported.tags = QStringList{QStringLiteral("qt"), QStringLiteral("导入")};
    imported.filePath = QStringLiteral("/tmp/import.md");
    imported.line = 0;
    legacy.setImportedCards({imported});
    QVERIFY(legacy.save());

    QFile file(legacyPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(root.value(QStringLiteral("cards")).toObject().size(), 2);
    const QJsonObject settings = root.value(QStringLiteral("settings")).toObject();
    QCOMPARE(settings.value(QStringLiteral("dailyNewLimit")).toInt(), 5);
    QCOMPARE(settings.value(QStringLiteral("dailyReviewLimit")).toInt(), 50);
    const QJsonObject reviewLog = root.value(QStringLiteral("reviewLog")).toObject();
    QVERIFY(reviewLog.contains(FlashcardStore::dateKey(now)));
    QCOMPARE(root.value(QStringLiteral("importedCards")).toArray().size(), 1);

    FlashcardStore migrated(legacyPath);
    QVERIFY(migrated.load());
    QCOMPARE(migrated.states().size(), 2);
    QCOMPARE(migrated.dailyNewLimit(), 5);
    QCOMPARE(migrated.dailyReviewLimit(), 50);
    QCOMPARE(migrated.importedCards().size(), 1);
    QCOMPARE(migrated.importedCards().first().id, QStringLiteral("imp-1"));
    QCOMPARE(migrated.importedCards().first().tags,
             QStringList({QStringLiteral("qt"), QStringLiteral("导入")}));
    QCOMPARE(migrated.dailyStatsFor(now).reviews, 1);
    QCOMPARE(migrated.dailyStatsFor(now).newCards, 1);

    // 扩展字段部分损坏时容错加载
    const QString tolerantPath = temp.filePath(QStringLiteral("tolerant.json"));
    QVERIFY(writeRawFile(
        tolerantPath,
        "{\"version\":1,\"cards\":{},"
        "\"settings\":{\"dailyNewLimit\":\"bad\"},"
        "\"reviewLog\":{\"2026-01-01\":{\"reviews\":-1},"
        "\"2026-01-02\":{\"reviews\":2,\"newCards\":1,\"good\":2}},"
        "\"importedCards\":[{\"id\":\"\",\"question\":\"x\"},"
        "{\"id\":\"imp\",\"question\":\"Q\",\"answer\":\"A\",\"tags\":[\"t\"]}]}"));
    FlashcardStore tolerant(tolerantPath);
    QVERIFY(tolerant.load());
    QCOMPARE(tolerant.dailyNewLimit(), 20);
    QCOMPARE(tolerant.dailyReviewLimit(), 100);
    QCOMPARE(tolerant.reviewLog().size(), 1);
    QVERIFY(!tolerant.reviewLog().contains(QStringLiteral("2026-01-01")));
    QCOMPARE(tolerant.dailyStats(QStringLiteral("2026-01-02")).reviews, 2);
    QCOMPARE(tolerant.importedCards().size(), 1);
    QCOMPARE(tolerant.importedCards().first().id, QStringLiteral("imp"));

    // mergeImportedCards：同 id 覆盖并保留原文件路径；相同内容去重；新卡追加
    QVector<FlashcardItem> base;
    FlashcardItem b1;
    b1.id = QStringLiteral("b1");
    b1.question = QStringLiteral("旧问题");
    b1.answer = QStringLiteral("旧答案");
    b1.filePath = QStringLiteral("/notes/b1.md");
    b1.line = 7;
    base.append(b1);
    FlashcardItem b2;
    b2.id = QStringLiteral("b2");
    b2.question = QStringLiteral("问题二");
    b2.answer = QStringLiteral("答案二");
    base.append(b2);

    QVector<FlashcardItem> overrides;
    FlashcardItem o1;
    o1.id = QStringLiteral("b1");
    o1.question = QStringLiteral("覆盖问题");
    o1.answer = QStringLiteral("覆盖答案");
    o1.tags = QStringList{QStringLiteral("覆盖")};
    overrides.append(o1);
    overrides.append(b2);
    FlashcardItem o3;
    o3.id = QStringLiteral("b3");
    o3.question = QStringLiteral("问题三");
    o3.answer = QStringLiteral("答案三");
    overrides.append(o3);

    const QVector<FlashcardItem> merged = FlashcardStore::mergeImportedCards(base, overrides);
    QCOMPARE(merged.size(), 3);
    QCOMPARE(merged.at(0).id, QStringLiteral("b1"));
    QCOMPARE(merged.at(0).question, QStringLiteral("覆盖问题"));
    QCOMPARE(merged.at(0).answer, QStringLiteral("覆盖答案"));
    QCOMPARE(merged.at(0).tags, QStringList({QStringLiteral("覆盖")}));
    QCOMPARE(merged.at(0).filePath, QStringLiteral("/notes/b1.md"));
    QCOMPARE(merged.at(0).line, 7);
    QCOMPARE(merged.at(1).id, QStringLiteral("b2"));
    QCOMPARE(merged.at(2).id, QStringLiteral("b3"));
}

void TestFlashcards::heatmapWidgetDataAndRendering()
{
    QCOMPARE(FlashcardHeatmapWidget::levelForCount(0), 0);
    QCOMPARE(FlashcardHeatmapWidget::levelForCount(3), 1);
    QCOMPARE(FlashcardHeatmapWidget::levelForCount(5), 2);
    QCOMPARE(FlashcardHeatmapWidget::levelForCount(10), 3);
    QCOMPARE(FlashcardHeatmapWidget::levelForCount(20), 4);

    const QDate endDate(2026, 12, 17);
    QMap<QString, DailyReviewStats> log;
    auto addStats = [&log](const QDate& date, int reviews, int newCards, int again, int good) {
        DailyReviewStats stats;
        stats.reviews = reviews;
        stats.newCards = newCards;
        stats.again = again;
        stats.good = good;
        log.insert(date.toString(Qt::ISODate), stats);
    };
    addStats(endDate.addDays(-1), 3, 1, 1, 2);
    addStats(endDate.addDays(-2), 5, 2, 0, 5);
    addStats(endDate.addDays(-3), 10, 3, 2, 8);
    addStats(endDate.addDays(-4), 25, 5, 4, 21);
    addStats(endDate.addDays(-10), 1, 1, 0, 1);

    FlashcardHeatmapWidget widget;
    QCOMPARE(widget.objectName(), QStringLiteral("FlashcardHeatmap"));
    QVERIFY(widget.accessibleName().contains(QStringLiteral("热力图")));
    QCOMPARE(widget.size(), QSize(132, 77));
    widget.setData(log, endDate);
    QCOMPARE(widget.endDate(), endDate);
    QCOMPARE(widget.startDate(), endDate.addDays(-83));

    const QVector<int> levels = widget.levels();
    QCOMPARE(levels.size(), 84);
    QCOMPARE(levels.last(), 0);
    QCOMPARE(widget.levelForDate(endDate), 0);
    QCOMPARE(widget.levelForDate(endDate.addDays(-1)), 1);
    QCOMPARE(widget.levelForDate(endDate.addDays(-2)), 2);
    QCOMPARE(widget.levelForDate(endDate.addDays(-3)), 3);
    QCOMPARE(widget.levelForDate(endDate.addDays(-4)), 4);
    QCOMPARE(widget.countForDate(endDate.addDays(-10)), 1);
    QCOMPARE(widget.countForDate(endDate.addDays(-5)), 0);
    QCOMPARE(widget.levelForDate(endDate.addDays(1)), 0);
    QCOMPARE(widget.levelForDate(endDate.addDays(-84)), 0);

    const QString tip = widget.tooltipForDate(endDate.addDays(-1));
    QVERIFY(tip.contains(endDate.addDays(-1).toString(Qt::ISODate)));
    QVERIFY(tip.contains(QStringLiteral("3 次")));
    QVERIFY(tip.contains(QStringLiteral("新卡 1")));
    QVERIFY(tip.contains(QStringLiteral("忘 1")));
    QVERIFY(widget.tooltipForDate(endDate).contains(QStringLiteral("复习 0 次")));
    QVERIFY(widget.tooltipForDate(endDate.addDays(-84)).isEmpty());

    widget.show();
    QCoreApplication::processEvents();
    widget.setDarkTheme(false);
    const QImage lightImage = widget.grab().toImage();
    QVERIFY(!lightImage.isNull());
    widget.setDarkTheme(true);
    QVERIFY(widget.isDarkTheme());
    const QImage darkImage = widget.grab().toImage();
    QVERIFY(!darkImage.isNull());
    QVERIFY(lightImage != darkImage);

    // 数据变化影响渲染
    widget.setDarkTheme(false);
    widget.setData(QMap<QString, DailyReviewStats>(), endDate);
    const QImage emptyImage = widget.grab().toImage();
    QVERIFY(emptyImage != lightImage);

    // 悬停 tooltip 事件
    widget.setData(log, endDate);
    const QDate target = endDate.addDays(-1);
    const int index = widget.startDate().daysTo(target);
    const int col = index / 7;
    const int row = index % 7;
    const QPoint cellCenter(1 + col * 11 + 4, 1 + row * 11 + 4);
    QToolTip::hideText();
    QHelpEvent help(QEvent::ToolTip, cellCenter, widget.mapToGlobal(cellCenter));
    QCoreApplication::sendEvent(&widget, &help);
    QCoreApplication::processEvents();
    QTRY_VERIFY(QToolTip::text().contains(target.toString(Qt::ISODate)));
    QToolTip::hideText();
}

void TestFlashcards::dialogDeckSelectorAndLimits()
{
    const qint64 day1 = QDateTime(QDate(2026, 12, 10), QTime(10, 0)).toMSecsSinceEpoch();
    const qint64 dayMs = static_cast<qint64>(kMsPerDay);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    // 牌组选择器
    {
        FlashcardStore store(temp.filePath(QStringLiteral("decks.json")));
        QVector<FlashcardItem> cards;
        cards.append(makeDeckCard(QStringLiteral("d1"), QStringLiteral("/notes/a.md"),
                                  QStringList{QStringLiteral("qt")}));
        cards.append(makeDeckCard(QStringLiteral("d2"), QStringLiteral("/notes/a.md"),
                                  QStringList{QStringLiteral("qt")}));
        cards.append(makeDeckCard(QStringLiteral("d3"), QStringLiteral("/notes/b.md"),
                                  QStringList{QStringLiteral("docs")}));
        cards.append(makeDeckCard(QStringLiteral("d4"), QString(), QStringList()));

        FlashcardDialog dialog(cards, &store, nullptr, day1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));

        auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("FlashcardDeckSelector"));
        auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
        auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
        QVERIFY(combo != nullptr);
        QVERIFY(progress != nullptr);
        QVERIFY(question != nullptr);
        QVERIFY(!combo->accessibleName().isEmpty());
        QCOMPARE(dialog.currentDeckId(), QStringLiteral("all"));
        QCOMPARE(combo->currentData().toString(), QStringLiteral("all"));
        QVERIFY(combo->findData(QStringLiteral("tag:qt")) >= 0);
        QVERIFY(combo->findData(QStringLiteral("tag:docs")) >= 0);
        QVERIFY(combo->findData(QStringLiteral("untagged")) >= 0);
        QVERIFY(combo->findData(QStringLiteral("folder:/notes")) >= 0);
        QVERIFY(combo->findData(QStringLiteral("file:/notes/a.md")) >= 0);
        QCOMPARE(combo->itemText(combo->findData(QStringLiteral("tag:qt"))),
                 QStringLiteral("标签：qt (2)"));
        QVERIFY(combo->itemText(combo->findData(QStringLiteral("all"))).contains(QStringLiteral("(4)")));
        QCOMPARE(dialog.decks().size(), combo->count());
        QCOMPARE(progress->text(), QStringLiteral("待复习 4 张"));

        QVERIFY(dialog.setDeck(QStringLiteral("tag:qt")));
        QCOMPARE(dialog.currentDeckId(), QStringLiteral("tag:qt"));
        QCOMPARE(combo->currentData().toString(), QStringLiteral("tag:qt"));
        QCOMPARE(progress->text(), QStringLiteral("待复习 2 张"));
        QVERIFY(question->text().contains(QStringLiteral("d1")));
        QCOMPARE(dialog.reviewedCount(), 0);

        QVERIFY(dialog.setDeck(QStringLiteral("file:/notes/a.md")));
        QCOMPARE(progress->text(), QStringLiteral("待复习 2 张"));
        QVERIFY(dialog.setDeck(QStringLiteral("folder:/notes")));
        QCOMPARE(progress->text(), QStringLiteral("待复习 3 张"));
        QVERIFY(dialog.setDeck(QStringLiteral("untagged")));
        QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
        QVERIFY(question->text().contains(QStringLiteral("d4")));

        QVERIFY(!dialog.setDeck(QStringLiteral("does-not-exist")));
        QCOMPARE(dialog.currentDeckId(), QStringLiteral("untagged"));

        // 通过下拉框 UI 切换牌组
        const int docsIndex = combo->findData(QStringLiteral("tag:docs"));
        QVERIFY(docsIndex >= 0);
        combo->setCurrentIndex(docsIndex);
        QTRY_COMPARE(progress->text(), QStringLiteral("待复习 1 张"));
        QCOMPARE(dialog.currentDeckId(), QStringLiteral("tag:docs"));
        QVERIFY(question->text().contains(QStringLiteral("d3")));
    }

    // 每日上限下拉框调整与持久化
    {
        const QString limitPath = temp.filePath(QStringLiteral("limit-ui.json"));
        FlashcardStore store(limitPath);
        store.setDailyLimits(7, 33);
        store.save();
        const QVector<FlashcardItem> cards = {makeDeckCard(QStringLiteral("l1"), QString(),
                                                           QStringList())};
        FlashcardDialog dialog(cards, &store, nullptr, day1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto* newSel = dialog.findChild<QComboBox*>(QStringLiteral("FlashcardNewLimitSelector"));
        auto* revSel = dialog.findChild<QComboBox*>(QStringLiteral("FlashcardReviewLimitSelector"));
        QVERIFY(newSel != nullptr);
        QVERIFY(revSel != nullptr);
        QVERIFY(!newSel->accessibleName().isEmpty());
        QVERIFY(!revSel->accessibleName().isEmpty());
        QCOMPARE(newSel->currentData().toInt(), 7);
        QCOMPARE(revSel->currentData().toInt(), 33);
        QVERIFY(newSel->findData(7) >= 0);
        QVERIFY(revSel->findData(33) >= 0);

        const int newIndex = newSel->findData(5);
        QVERIFY(newIndex >= 0);
        newSel->setCurrentIndex(newIndex);
        QCOMPARE(store.dailyNewLimit(), 5);
        const int revIndex = revSel->findData(20);
        QVERIFY(revIndex >= 0);
        revSel->setCurrentIndex(revIndex);
        QCOMPARE(store.dailyReviewLimit(), 20);
        FlashcardStore reloaded(limitPath);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.dailyNewLimit(), 5);
        QCOMPARE(reloaded.dailyReviewLimit(), 20);
    }

    // 新卡每日上限：超限卡不评分不消耗；重置今日恢复；次日恢复
    {
        const QString path = temp.filePath(QStringLiteral("new-limit.json"));
        FlashcardStore store(path);
        store.setDailyLimits(2, 100);
        store.save();
        QVector<FlashcardItem> cards;
        cards.append(makeDeckCard(QStringLiteral("n1"), QString(), QStringList()));
        cards.append(makeDeckCard(QStringLiteral("n2"), QString(), QStringList()));
        cards.append(makeDeckCard(QStringLiteral("n3"), QString(), QStringList()));

        FlashcardDialog dialog(cards, &store, nullptr, day1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
        auto* stats = dialog.findChild<QLabel*>(QStringLiteral("FlashcardDailyStatsLabel"));
        auto* finished = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedLabel"));
        auto* finishedHint = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedHintLabel"));
        auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
        auto* good = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
        QVERIFY(progress != nullptr);
        QVERIFY(stats != nullptr);
        QVERIFY(finished != nullptr);
        QVERIFY(finishedHint != nullptr);
        QVERIFY(showAnswer != nullptr);
        QVERIFY(good != nullptr);
        QVERIFY(!stats->accessibleName().isEmpty());
        QCOMPARE(progress->text(), QStringLiteral("待复习 2 张"));
        QVERIFY(stats->text().contains(QStringLiteral("今日已复习 0 次")));
        QVERIFY(stats->text().contains(QStringLiteral("剩余新卡 2")));
        QVERIFY(stats->text().contains(QStringLiteral("待复习 2 张")));

        QTest::mouseClick(showAnswer, Qt::LeftButton);
        QTest::mouseClick(good, Qt::LeftButton);
        QCOMPARE(dialog.reviewedCount(), 1);
        QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
        QTest::mouseClick(showAnswer, Qt::LeftButton);
        QTest::mouseClick(good, Qt::LeftButton);
        QCOMPARE(dialog.reviewedCount(), 2);
        QCOMPARE(progress->text(), QStringLiteral("待复习 0 张"));
        QVERIFY(finished->isVisible());
        QCOMPARE(finished->text(), QStringLiteral("今日复习完成"));
        QVERIFY(finishedHint->text().contains(QStringLiteral("今日已完成")));
        QVERIFY(stats->text().contains(QStringLiteral("今日已完成")));
        QCOMPARE(store.stateFor(QStringLiteral("n3")).reviews, 0);
        QVERIFY(!store.states().contains(QStringLiteral("n3")));
        QCOMPARE(store.states().size(), 2);
        const DailyReviewStats todayStats = store.dailyStatsFor(day1);
        QCOMPARE(todayStats.reviews, 2);
        QCOMPARE(todayStats.newCards, 2);
        QCOMPARE(todayStats.reviewCards(), 0);

        auto* returnButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardReturnButton"));
        auto* restartButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardRestartButton"));
        auto* resetButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardResetTodayButton"));
        QVERIFY(returnButton != nullptr);
        QVERIFY(restartButton != nullptr);
        QVERIFY(resetButton != nullptr);
        QVERIFY(!returnButton->accessibleName().isEmpty());
        QVERIFY(!restartButton->accessibleName().isEmpty());
        QVERIFY(!resetButton->accessibleName().isEmpty());

        // 重新开始：上限仍耗尽，仍在完成页
        QTest::mouseClick(restartButton, Qt::LeftButton);
        QCOMPARE(dialog.reviewedCount(), 0);
        QVERIFY(finished->isVisible());
        QVERIFY(finishedHint->text().contains(QStringLiteral("今日已完成")));

        // 重置今日：额度恢复，第三张卡可复习
        QTest::mouseClick(resetButton, Qt::LeftButton);
        QCOMPARE(dialog.reviewedCount(), 0);
        QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
        QCOMPARE(dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"))->text(),
                 QStringLiteral("问题 n3"));
        QVERIFY(!stats->text().contains(QStringLiteral("今日已完成")));
        QCOMPARE(store.dailyStatsFor(day1).reviews, 0);

        // 返回按钮
        dialog.setDeck(QStringLiteral("all"));
        QTest::mouseClick(showAnswer, Qt::LeftButton);
        QTest::mouseClick(good, Qt::LeftButton);
        QTest::mouseClick(returnButton, Qt::LeftButton);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
    }

    // 次日额度恢复
    {
        const QString path = temp.filePath(QStringLiteral("next-day.json"));
        FlashcardStore store(path);
        store.setDailyLimits(2, 100);
        store.save();
        QVector<FlashcardItem> cards;
        cards.append(makeDeckCard(QStringLiteral("m1"), QString(), QStringList()));
        cards.append(makeDeckCard(QStringLiteral("m2"), QString(), QStringList()));
        cards.append(makeDeckCard(QStringLiteral("m3"), QString(), QStringList()));

        FlashcardDialog day1Dialog(cards, &store, nullptr, day1);
        day1Dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&day1Dialog));
        auto* showAnswer = day1Dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
        auto* good = day1Dialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
        for (int i = 0; i < 2; ++i) {
            QTest::mouseClick(showAnswer, Qt::LeftButton);
            QTest::mouseClick(good, Qt::LeftButton);
        }
        QVERIFY(!store.states().contains(QStringLiteral("m3")));
        QCOMPARE(store.dailyStatsFor(day1).newCards, 2);

        const qint64 day2 = day1 + dayMs + 1000;
        FlashcardDialog day2Dialog(cards, &store, nullptr, day2);
        day2Dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&day2Dialog));
        auto* progress = day2Dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
        auto* stats = day2Dialog.findChild<QLabel*>(QStringLiteral("FlashcardDailyStatsLabel"));
        QVERIFY(progress != nullptr);
        QVERIFY(stats != nullptr);
        QCOMPARE(progress->text(), QStringLiteral("待复习 3 张"));
        QVERIFY(stats->text().contains(QStringLiteral("今日已复习 0 次")));
        QVERIFY(stats->text().contains(QStringLiteral("剩余新卡 2")));
        QCOMPARE(store.dailyStatsFor(day2).reviews, 0);
        QCOMPARE(store.dailyStatsFor(day1).reviews, 2);
    }

    // 已有卡片每日复习上限
    {
        const QString path = temp.filePath(QStringLiteral("review-limit.json"));
        FlashcardStore store(path);
        const qint64 day0 = day1 - 2 * dayMs;
        store.recordReview(QStringLiteral("r1"), FlashcardStore::GradeAgain, day0);
        store.recordReview(QStringLiteral("r2"), FlashcardStore::GradeAgain, day0);
        store.setDailyLimits(20, 1);
        store.save();
        QVector<FlashcardItem> cards;
        cards.append(makeDeckCard(QStringLiteral("r1"), QString(), QStringList()));
        cards.append(makeDeckCard(QStringLiteral("r2"), QString(), QStringList()));

        FlashcardDialog dialog(cards, &store, nullptr, day1);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
        auto* hint = dialog.findChild<QLabel*>(QStringLiteral("FlashcardFinishedHintLabel"));
        auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
        auto* good = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
        QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
        QTest::mouseClick(showAnswer, Qt::LeftButton);
        QTest::mouseClick(good, Qt::LeftButton);
        QCOMPARE(progress->text(), QStringLiteral("待复习 0 张"));
        QVERIFY(hint->text().contains(QStringLiteral("今日已完成")));
        QCOMPARE(store.stateFor(QStringLiteral("r2")).reviews, 1);
        const DailyReviewStats stats = store.dailyStatsFor(day1);
        QCOMPARE(stats.reviewCards(), 1);
        QCOMPARE(stats.newCards, 0);
    }
}

void TestFlashcards::dialogCsvImportExportAndScroll()
{
    const qint64 day1 = QDateTime(QDate(2026, 12, 10), QTime(10, 0)).toMSecsSinceEpoch();
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    QString longQuestion = QStringLiteral("长问题开始");
    for (int i = 0; i < 45; ++i) {
        longQuestion += QStringLiteral("\n问题行 %1：用于验证答案显示后的自动滚动行为").arg(i + 1);
    }
    FlashcardItem longCard;
    longCard.id = QStringLiteral("long-card");
    longCard.filePath = QStringLiteral("/notes/long.md");
    longCard.question = longQuestion;
    longCard.answer = QStringLiteral("答案首行\n答案第二行\n答案第三行");
    longCard.tags = QStringList{QStringLiteral("qt")};
    longCard.line = 1;

    FlashcardItem shortCard;
    shortCard.id = QStringLiteral("short-card");
    shortCard.filePath = QStringLiteral("/notes/short.md");
    shortCard.question = QStringLiteral("短问题");
    shortCard.answer = QStringLiteral("短答案");
    shortCard.tags = QStringList{QStringLiteral("docs")};
    shortCard.line = 1;

    const QVector<FlashcardItem> cards = {longCard, shortCard};
    FlashcardStore store(temp.filePath(QStringLiteral("flashcards.json")));
    FlashcardDialog dialog(cards, &store, nullptr, day1);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("FlashcardCardScroll"));
    auto* answer = dialog.findChild<QLabel*>(QStringLiteral("FlashcardAnswerLabel"));
    auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
    auto* importButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardImportCsvButton"));
    auto* exportButton = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardExportCsvButton"));
    QVERIFY(scroll != nullptr);
    QVERIFY(answer != nullptr);
    QVERIFY(showAnswer != nullptr);
    QVERIFY(importButton != nullptr);
    QVERIFY(exportButton != nullptr);
    QCOMPARE(importButton->text(), QStringLiteral("导入 CSV…"));
    QCOMPARE(exportButton->text(), QStringLiteral("导出 CSV…"));
    QVERIFY(!importButton->accessibleName().isEmpty());
    QVERIFY(!exportButton->accessibleName().isEmpty());
    QVERIFY(!answer->isVisible());

    // 显示答案后自动滚动到答案区域
    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QVERIFY(answer->isVisible());
    QCoreApplication::processEvents();
    QScrollBar* bar = scroll->verticalScrollBar();
    QVERIFY(bar != nullptr);
    QVERIFY(bar->maximum() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(bar->value() > 0, 2000);
    const QRect answerInViewport(answer->mapTo(scroll->viewport(), QPoint(0, 0)),
                                 answer->size());
    QVERIFY(scroll->viewport()->rect().intersects(answerInViewport));

    // 导出全部牌组并回读
    const QString allCsvPath = temp.filePath(QStringLiteral("all.csv"));
    QString error = QStringLiteral("旧错误");
    QVERIFY2(dialog.exportCsvToFile(allCsvPath, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QFile allFile(allCsvPath);
    QVERIFY(allFile.open(QIODevice::ReadOnly));
    const QByteArray allBytes = allFile.readAll();
    allFile.close();
    QVERIFY(allBytes.startsWith(QByteArray::fromHex("EFBBBF")));
    const QString allText = QString::fromUtf8(allBytes.mid(3));
    QVERIFY(allText.contains(QStringLiteral("全部卡片")));
    FlashcardCsvImportResult roundTrip =
        FlashcardStore::importCsv(allBytes, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY(roundTrip.ok);
    QCOMPARE(roundTrip.imported, 2);
    QCOMPARE(roundTrip.mergedCards.at(0).answer, longCard.answer);
    QCOMPARE(roundTrip.mergedCards.at(0).question, longCard.question);

    // 按牌组导出
    QVERIFY(dialog.setDeck(QStringLiteral("tag:qt")));
    const QString qtCsvPath = temp.filePath(QStringLiteral("qt.csv"));
    QVERIFY2(dialog.exportCsvToFile(qtCsvPath, &error), qPrintable(error));
    QFile qtFile(qtCsvPath);
    QVERIFY(qtFile.open(QIODevice::ReadOnly));
    const QByteArray qtBytes = qtFile.readAll();
    qtFile.close();
    QVERIFY(QString::fromUtf8(qtBytes.mid(3)).contains(QStringLiteral("标签：qt")));
    roundTrip = FlashcardStore::importCsv(qtBytes, QVector<FlashcardItem>(), CsvDuplicatePolicy::Skip);
    QVERIFY(roundTrip.ok);
    QCOMPARE(roundTrip.imported, 1);
    QCOMPARE(roundTrip.mergedCards.at(0).id, QStringLiteral("long-card"));

    error = QStringLiteral("旧错误");
    QVERIFY(!dialog.exportCsvToFile(QString(), &error));
    QVERIFY(!error.isEmpty());

    // 导入：含重复、复杂字段与无效行
    FlashcardItem importedCard;
    importedCard.id = QStringLiteral("imp-1");
    importedCard.question = QStringLiteral("新导入问题,带逗号");
    importedCard.answer = QStringLiteral("新答案\n第二行");
    importedCard.tags = QStringList{QStringLiteral("导入"), QStringLiteral("标签")};
    importedCard.filePath = QStringLiteral("/imports/new.md");
    const QByteArray importBytes = FlashcardStore::exportCsv({longCard, importedCard},
                                                             QStringLiteral("全部卡片"))
        + QByteArray(",缺少问题,,,,\r\n");
    const QString importPath = temp.filePath(QStringLiteral("import.csv"));
    QVERIFY(writeRawFile(importPath, importBytes));

    QSignalSpy statusSpy(&dialog, &FlashcardDialog::statusMessage);
    error.clear();
    const FlashcardCsvImportResult imported =
        dialog.importCsvFromFile(importPath, CsvDuplicatePolicy::Skip, &error);
    QVERIFY2(imported.ok, qPrintable(imported.error));
    QCOMPARE(imported.imported, 1);
    QCOMPARE(imported.skippedDuplicates, 1);
    QCOMPARE(imported.invalidRows, 1);
    QVERIFY(error.contains(QStringLiteral("不能为空")));
    QVERIFY(!statusSpy.isEmpty());
    QCOMPARE(store.importedCards().size(), 1);
    QCOMPARE(store.importedCards().first().id, QStringLiteral("imp-1"));
    QCOMPARE(store.importedCards().first().answer, QStringLiteral("新答案\n第二行"));

    FlashcardStore persisted(temp.filePath(QStringLiteral("flashcards.json")));
    QVERIFY(persisted.load());
    QCOMPARE(persisted.importedCards().size(), 1);
    QCOMPARE(persisted.importedCards().first().question, QStringLiteral("新导入问题,带逗号"));

    // 牌组计数与重新筛选
    const QVector<FlashcardDeck> decks = dialog.decks();
    const FlashcardDeck* allDeck = findDeckById(decks, QStringLiteral("all"));
    QVERIFY(allDeck != nullptr);
    QCOMPARE(allDeck->cardCount, 3);
    const FlashcardDeck* importedTagDeck = findDeckById(decks, QStringLiteral("tag:导入"));
    QVERIFY(importedTagDeck != nullptr);
    QCOMPARE(importedTagDeck->cardCount, 1);
    const FlashcardDeck* importedFileDeck = findDeckById(decks, QStringLiteral("file:/imports/new.md"));
    QVERIFY(importedFileDeck != nullptr);
    QCOMPARE(importedFileDeck->title, QStringLiteral("new.md"));

    QVERIFY(dialog.setDeck(QStringLiteral("tag:导入")));
    auto* progress = dialog.findChild<QLabel*>(QStringLiteral("FlashcardProgressLabel"));
    auto* question = dialog.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
    QCOMPARE(progress->text(), QStringLiteral("待复习 1 张"));
    QCOMPARE(question->text(), QStringLiteral("新导入问题,带逗号"));
    auto* good = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QTest::mouseClick(good, Qt::LeftButton);
    QCOMPARE(store.stateFor(QStringLiteral("imp-1")).reviews, 1);

    // 导入失败不改动状态
    error.clear();
    FlashcardCsvImportResult failed =
        dialog.importCsvFromFile(temp.filePath(QStringLiteral("missing.csv")),
                                 CsvDuplicatePolicy::Skip,
                                 &error);
    QVERIFY(!failed.ok);
    QVERIFY(error.contains(QStringLiteral("不存在")));
    QCOMPARE(store.importedCards().size(), 1);

    const QString brokenPath = temp.filePath(QStringLiteral("broken.csv"));
    QVERIFY(writeRawFile(brokenPath, QByteArray("front,back\r\n\"未闭合,答案\r\n")));
    error.clear();
    failed = dialog.importCsvFromFile(brokenPath, CsvDuplicatePolicy::Skip, &error);
    QVERIFY(!failed.ok);
    QVERIFY(error.contains(QStringLiteral("引号未闭合")));
    QCOMPARE(store.importedCards().size(), 1);
    QCOMPARE(dialog.decks().size(), decks.size());

    // Overwrite 覆盖并持久化，重新打开对话框时合并覆盖内容
    {
        const QString overStorePath = temp.filePath(QStringLiteral("overwrite-store.json"));
        FlashcardStore overStore(overStorePath);
        FlashcardItem baseCard;
        baseCard.id = QStringLiteral("ov-1");
        baseCard.question = QStringLiteral("旧问题");
        baseCard.answer = QStringLiteral("旧答案");
        baseCard.tags = QStringList{QStringLiteral("旧标签")};
        baseCard.filePath = QStringLiteral("/notes/old.md");
        const QVector<FlashcardItem> overCards = {baseCard};

        FlashcardItem updated = baseCard;
        updated.question = QStringLiteral("覆盖问题");
        updated.answer = QStringLiteral("覆盖答案");
        updated.tags = QStringList{QStringLiteral("新标签")};
        updated.filePath = QStringLiteral("/notes/new.md");
        const QString overPath = temp.filePath(QStringLiteral("overwrite.csv"));
        QVERIFY(writeRawFile(overPath, FlashcardStore::exportCsv({updated}, QStringLiteral("全部卡片"))));

        FlashcardDialog overDialog(overCards, &overStore, nullptr, day1);
        QString overError;
        const FlashcardCsvImportResult overResult =
            overDialog.importCsvFromFile(overPath, CsvDuplicatePolicy::Overwrite, &overError);
        QVERIFY2(overResult.ok, qPrintable(overResult.error));
        QCOMPARE(overResult.overwritten, 1);
        QCOMPARE(overResult.imported, 0);
        QVERIFY(overError.isEmpty());
        QCOMPARE(overStore.importedCards().size(), 1);
        QCOMPARE(overStore.importedCards().first().question, QStringLiteral("覆盖问题"));

        FlashcardDialog reopened(overCards, &overStore, nullptr, day1);
        reopened.show();
        QVERIFY(QTest::qWaitForWindowExposed(&reopened));
        auto* reopenedQuestion = reopened.findChild<QLabel*>(QStringLiteral("FlashcardQuestionLabel"));
        QVERIFY(reopenedQuestion != nullptr);
        QCOMPARE(reopenedQuestion->text(), QStringLiteral("覆盖问题"));
    }
}

void TestFlashcards::dialogThemesAndScreenshot()
{
    const qint64 now = QDateTime(QDate(2026, 12, 17), QTime(11, 0)).toMSecsSinceEpoch();
    const qint64 dayMs = static_cast<qint64>(kMsPerDay);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    FlashcardStore store(temp.filePath(QStringLiteral("theme-store.json")));
    // 构造最近几个月的复习日志用于热力图展示
    const int offsets[] = {0, -1, -2, -3, -5, -9, -16, -30, -45, -60};
    const int counts[] = {2, 5, 10, 25, 3, 7, 1, 12, 6, 4};
    for (int k = 0; k < static_cast<int>(sizeof(offsets) / sizeof(offsets[0])); ++k) {
        for (int i = 0; i < counts[k]; ++i) {
            const QString id = QStringLiteral("seed-%1-%2").arg(k).arg(i);
            store.recordReview(id, i % 4, now + static_cast<qint64>(offsets[k]) * dayMs);
        }
    }

    QVector<FlashcardItem> cards;
    FlashcardItem a = makeDeckCard(QStringLiteral("card-a"), QStringLiteral("/notes/qt-guide.md"),
                                   QStringList{QStringLiteral("qt")});
    a.question = QStringLiteral("问题一：什么是间隔重复？");
    a.answer = QStringLiteral("答案一：按遗忘曲线安排复习间隔。");
    cards.append(a);
    FlashcardItem b = makeDeckCard(QStringLiteral("card-b"), QStringLiteral("/notes/qt-guide.md"),
                                   QStringList{QStringLiteral("qt")});
    b.question = QStringLiteral("问题二：Qt 使用哪个许可证？");
    b.answer = QStringLiteral("答案二：LGPL / 商业许可。");
    cards.append(b);
    FlashcardItem c = makeDeckCard(QStringLiteral("card-c"), QStringLiteral("/notes/docs/c.md"),
                                   QStringList{QStringLiteral("docs")});
    cards.append(c);
    FlashcardItem d = makeDeckCard(QStringLiteral("card-d"), QString(), QStringList());
    cards.append(d);

    const QString shotDir = qEnvironmentVariable("QINGMO_KNOW_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(shotDir));
    }
    const QString originalStyle = qApp->styleSheet();

    FlashcardDialog dialog(cards, &store, nullptr, now);
    QVERIFY(dialog.setDeck(QStringLiteral("tag:qt")));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* showAnswer = dialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
    auto* heatmap = dialog.findChild<FlashcardHeatmapWidget*>(QStringLiteral("FlashcardHeatmap"));
    auto* deckSelector = dialog.findChild<QComboBox*>(QStringLiteral("FlashcardDeckSelector"));
    QVERIFY(showAnswer != nullptr);
    QVERIFY(heatmap != nullptr);
    QVERIFY(deckSelector != nullptr);
    QVERIFY(!heatmap->accessibleName().isEmpty());
    QTest::mouseClick(showAnswer, Qt::LeftButton);
    QCoreApplication::processEvents();

    QImage lightHeatmap;
    QImage darkHeatmap;
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        dialog.setDarkTheme(theme.dark);
        QCoreApplication::processEvents();
        const QPixmap shot = dialog.grab();
        QVERIFY(!shot.isNull());
        QCOMPARE(shot.width(), 620);
        QCOMPARE(shot.height(), 460);
        const QImage heatImage = heatmap->grab().toImage();
        QVERIFY(!heatImage.isNull());
        if (themeId == QStringLiteral("simple")) {
            lightHeatmap = heatImage;
        } else {
            darkHeatmap = heatImage;
        }
        if (!shotDir.isEmpty()) {
            const QString name = themeId == QStringLiteral("simple")
                ? QStringLiteral("flashcards_light.png")
                : QStringLiteral("flashcards_dark.png");
            const QString path = QDir(shotDir).filePath(name);
            QVERIFY2(shot.save(path), qPrintable(path));
            const QString heatPath = QDir(shotDir).filePath(
                QStringLiteral("flashcards_heatmap_%1.png").arg(themeId));
            QVERIFY2(heatImage.save(heatPath), qPrintable(heatPath));
        }
    }
    QVERIFY(lightHeatmap != darkHeatmap);

    // 达到每日上限的完成页截图
    FlashcardStore limitStore(temp.filePath(QStringLiteral("limit-shot.json")));
    limitStore.setDailyLimits(1, 100);
    limitStore.save();
    QVector<FlashcardItem> limitCards;
    limitCards.append(makeDeckCard(QStringLiteral("limit-1"), QStringLiteral("/notes/qt-guide.md"),
                                   QStringList{QStringLiteral("qt")}));
    limitCards.append(makeDeckCard(QStringLiteral("limit-2"), QStringLiteral("/notes/qt-guide.md"),
                                   QStringList{QStringLiteral("qt")}));
    FlashcardDialog limitDialog(limitCards, &limitStore, nullptr, now);
    limitDialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&limitDialog));
    auto* limitAnswer = limitDialog.findChild<QPushButton*>(QStringLiteral("FlashcardShowAnswerButton"));
    auto* limitGood = limitDialog.findChild<QPushButton*>(QStringLiteral("FlashcardGoodButton"));
    QTest::mouseClick(limitAnswer, Qt::LeftButton);
    QTest::mouseClick(limitGood, Qt::LeftButton);
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        limitDialog.setDarkTheme(theme.dark);
        QCoreApplication::processEvents();
        const QPixmap shot = limitDialog.grab();
        QVERIFY(!shot.isNull());
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("flashcards_finished_%1.png").arg(themeId));
            QVERIFY2(shot.save(path), qPrintable(path));
        }
    }

    qApp->setStyleSheet(originalStyle);
    QCoreApplication::processEvents();
}

QTEST_MAIN(TestFlashcards)
#include "test_flashcards.moc"
