// QingMo - 模板存储与模板对话框单元测试（offscreen）
#include "knowledge/databaseviewstore.h"
#include "knowledge/templatestore.h"
#include "theme.h"
#include "ui/templatedialog.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTime>
#include <QTimer>
#include <QtTest>

using namespace qingmo;

namespace {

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

QByteArray readRawFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

QPushButton* findButtonByText(QWidget* root, const QString& text)
{
    const QList<QPushButton*> buttons = root->findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button && button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

int findRowByText(QListWidget* list, const QString& text)
{
    for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->text() == text) {
            return row;
        }
    }
    return -1;
}

SnippetTemplate makeTemplate(const QString& name,
                             const QString& category,
                             const QString& content)
{
    SnippetTemplate item;
    item.name = name;
    item.category = category;
    item.content = content;
    item.description = QStringLiteral("测试描述");
    return item;
}

/** 创建带两个示例模板的临时存储。 */
bool prepareStore(const QString& path,
                  TemplateStore* store,
                  SnippetTemplate* meeting,
                  SnippetTemplate* review)
{
    *meeting = makeTemplate(QStringLiteral("会议纪要模板"),
                            QStringLiteral("模板"),
                            QStringLiteral("# {{title}}\n日期：{{date}}"));
    meeting->id = QStringLiteral("tpl-meeting");
    *review = makeTemplate(QStringLiteral("代码 Review 模板"),
                           QStringLiteral("模板"),
                           QStringLiteral("Review 时间：{{time}}"));
    review->id = QStringLiteral("tpl-review");
    if (!store->add(meeting)) {
        return false;
    }
    if (!store->add(review)) {
        return false;
    }
    if (!store->save()) {
        return false;
    }
    return QFileInfo::exists(path);
}

/** 构造分享包中的单条模板 JSON 对象。 */
QJsonObject makeShareTemplateJson(const QString& name,
                                  const QString& content,
                                  const QString& category = QStringLiteral("模板"),
                                  const QString& description = QString())
{
    QJsonObject obj;
    obj.insert(QStringLiteral("name"), name);
    obj.insert(QStringLiteral("content"), content);
    obj.insert(QStringLiteral("category"), category);
    obj.insert(QStringLiteral("description"), description);
    return obj;
}

/** 构造合法分享包根 JSON 对象。 */
QJsonObject makeShareRoot(const QJsonArray& templates)
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-template"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("exportedAt"), QStringLiteral("2026-12-17T08:00:00.000Z"));
    root.insert(QStringLiteral("templates"), templates);
    return root;
}

/** 序列化分享包 JSON 对象。 */
QByteArray shareJsonBytes(const QJsonObject& root)
{
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

/** 判断存储中是否存在指定名称的模板（测试辅助）。 */
bool hasTemplateNamed(const TemplateStore& store, const QString& name)
{
    const QVector<SnippetTemplate> items = store.all();
    for (const SnippetTemplate& item : items) {
        if (item.name == name) {
            return true;
        }
    }
    return false;
}

/** 按名称返回模板副本；不存在返回默认构造对象（测试辅助）。 */
SnippetTemplate templateNamed(const TemplateStore& store, const QString& name)
{
    const QVector<SnippetTemplate> items = store.all();
    for (const SnippetTemplate& item : items) {
        if (item.name == name) {
            return item;
        }
    }
    return SnippetTemplate();
}

} // namespace

class TestTemplates : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void storeLoadMissingAndEnsureDefaults();
    void storeSaveLoadAddUpdateRemoveRoundTrip();
    void storeRejectsInvalidIdAndDuplicateName();
    void storeSortsCategoriesAndAll();
    void storeCorruptedJsonDoesNotCrash();
    void expandVariablesReplacesDateTimeTitle();
    void dialogLoadsAndSavesEdits();
    void dialogInsertExpandsVariables();
    void dialogSearchFilter();
    void dialogWorksWithEmptyStore();
    void dialogShareExportSelectedAndAll();
    void dialogShareImportPoliciesAndErrors();
    void dialogSaveDeleteFailuresAndValidation();
    void dialogImportButtonConflictPolicyFlow();

    void sharePackageExportAndImportSkip();
    void sharePackageImportRenameAndOverwrite();
    void sharePackageValidationAndLimits();
    void sharePackageFileRoundTrip();
    void extractVariablesFromContent();

    void viewStoreRoundTripAndCrud();
    void viewStoreCorruptedAndEdgeFiles();

    void expandTemplateCursorSelectionSemantics();
    void saveDocumentAsTemplateValidationAndPersistence();
    void dialogCursorSelectionAndSaveDocument();
    void dialogThemesAndScreenshot();

private:
    QTemporaryDir m_configDir;
};

void TestTemplates::initTestCase()
{
    // 隔离配置目录，避免测试读写真实用户配置
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_configDir.isValid());
    qputenv("XDG_CONFIG_HOME", m_configDir.path().toUtf8());
}

void TestTemplates::storeLoadMissingAndEnsureDefaults()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("config/templates.json"));

    TemplateStore store(path);
    QCOMPARE(store.filePath(), path);
    QVERIFY(!store.load());
    QVERIFY(store.all().isEmpty());

    store.ensureDefaults();
    const QVector<SnippetTemplate> defaults = store.all();
    QVERIFY(defaults.size() >= 2);
    QVERIFY(defaults.size() <= 3);

    QStringList names;
    const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9_-]+$"));
    for (const SnippetTemplate& item : defaults) {
        QVERIFY(idPattern.match(item.id).hasMatch());
        QVERIFY(!item.name.isEmpty());
        QVERIFY(!item.category.isEmpty());
        QVERIFY(!item.content.isEmpty());
        QVERIFY(item.updatedAtMs > 0);
        names.append(item.name);
    }
    QVERIFY(names.contains(QStringLiteral("会议纪要模板")));
    QVERIFY(names.contains(QStringLiteral("代码 Review 模板")));
    QVERIFY(names.contains(QStringLiteral("TODO 代码片段")));
    QVERIFY(store.categories().contains(QStringLiteral("模板")));
    QVERIFY(store.categories().contains(QStringLiteral("代码片段")));

    // 重复调用不重复添加
    const int countBefore = store.all().size();
    store.ensureDefaults();
    QCOMPARE(store.all().size(), countBefore);

    // 默认模板应已落盘且可重新加载
    QVERIFY(QFileInfo::exists(path));
    TemplateStore reloaded(path);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.all().size(), countBefore);
}

void TestTemplates::storeSaveLoadAddUpdateRemoveRoundTrip()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("data/templates.json"));
    TemplateStore store(path);
    QVERIFY(store.all().isEmpty());

    SnippetTemplate autoId = makeTemplate(QStringLiteral("待办片段"),
                                          QStringLiteral("代码片段"),
                                          QStringLiteral("- [ ] 待办 {{date}}"));
    QString error = QStringLiteral("旧错误");
    QVERIFY2(store.add(&autoId, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(autoId.id.startsWith(QStringLiteral("snip-")));
    QVERIFY(autoId.updatedAtMs > 0);
    const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9_-]+$"));
    QVERIFY(idPattern.match(autoId.id).hasMatch());

    SnippetTemplate custom = makeTemplate(QStringLiteral("会议纪要"),
                                          QStringLiteral("模板"),
                                          QStringLiteral("# {{title}}\n{{date}} {{time}}"));
    custom.id = QStringLiteral("custom_id-1");
    custom.description = QStringLiteral("自定义描述");
    custom.updatedAtMs = 123456;
    QVERIFY2(store.add(&custom, &error), qPrintable(error));
    QCOMPARE(custom.updatedAtMs, qint64(123456));
    QCOMPARE(store.all().size(), 2);
    QVERIFY(store.find(autoId.id) != nullptr);
    QCOMPARE(store.find(custom.id)->description, QStringLiteral("自定义描述"));

    QVERIFY(store.save());
    QVERIFY(QFileInfo::exists(path));
    const QJsonDocument doc = QJsonDocument::fromJson(readRawFile(path));
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    QVERIFY(root.value(QStringLiteral("templates")).isArray());
    QCOMPARE(root.value(QStringLiteral("templates")).toArray().size(), 2);

    // 重新加载核对字段
    TemplateStore reloaded(path);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.all().size(), 2);
    const SnippetTemplate* loadedCustom = reloaded.find(custom.id);
    QVERIFY(loadedCustom != nullptr);
    QCOMPARE(loadedCustom->name, custom.name);
    QCOMPARE(loadedCustom->category, custom.category);
    QCOMPARE(loadedCustom->content, custom.content);
    QCOMPARE(loadedCustom->description, custom.description);
    QCOMPARE(loadedCustom->updatedAtMs, qint64(123456));
    const SnippetTemplate* loadedAuto = reloaded.find(autoId.id);
    QVERIFY(loadedAuto != nullptr);
    QCOMPARE(loadedAuto->name, autoId.name);

    // 更新
    SnippetTemplate updated = custom;
    updated.name = QStringLiteral("会议纪要（新版）");
    updated.content = QStringLiteral("更新后的内容");
    updated.updatedAtMs = 0;
    error = QStringLiteral("旧错误");
    QVERIFY2(reloaded.update(updated, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const SnippetTemplate* afterUpdate = reloaded.find(custom.id);
    QVERIFY(afterUpdate != nullptr);
    QCOMPARE(afterUpdate->name, QStringLiteral("会议纪要（新版）"));
    QCOMPARE(afterUpdate->content, QStringLiteral("更新后的内容"));
    QVERIFY(afterUpdate->updatedAtMs > 0);
    QVERIFY(reloaded.save());

    TemplateStore reloaded2(path);
    QVERIFY(reloaded2.load());
    QCOMPARE(reloaded2.find(custom.id)->name, QStringLiteral("会议纪要（新版）"));
    QCOMPARE(reloaded2.all().size(), 2);

    // 删除
    QVERIFY(reloaded2.remove(autoId.id));
    QVERIFY(reloaded2.find(autoId.id) == nullptr);
    QVERIFY(!reloaded2.remove(autoId.id));
    QVERIFY(reloaded2.save());

    TemplateStore reloaded3(path);
    QVERIFY(reloaded3.load());
    QCOMPARE(reloaded3.all().size(), 1);
    QVERIFY(reloaded3.find(autoId.id) == nullptr);
    QVERIFY(reloaded3.find(custom.id) != nullptr);
}

void TestTemplates::storeRejectsInvalidIdAndDuplicateName()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    TemplateStore store(temp.filePath(QStringLiteral("templates.json")));

    SnippetTemplate first = makeTemplate(QStringLiteral("同名模板"),
                                         QStringLiteral("模板"),
                                         QStringLiteral("内容一"));
    QVERIFY(store.add(&first));

    // 非法 id
    SnippetTemplate badId = makeTemplate(QStringLiteral("其他模板"),
                                         QStringLiteral("模板"),
                                         QStringLiteral("内容"));
    badId.id = QStringLiteral("bad id!");
    QString error;
    QVERIFY(!store.add(&badId, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("不合法")));
    QVERIFY(store.find(badId.id) == nullptr);
    QCOMPARE(store.all().size(), 1);

    // 同分类同名拒绝
    SnippetTemplate duplicate = makeTemplate(QStringLiteral("同名模板"),
                                             QStringLiteral("模板"),
                                             QStringLiteral("内容二"));
    error.clear();
    QVERIFY(!store.add(&duplicate, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.all().size(), 1);

    // 不同分类允许同名
    SnippetTemplate otherCategory = makeTemplate(QStringLiteral("同名模板"),
                                                 QStringLiteral("代码片段"),
                                                 QStringLiteral("内容三"));
    QVERIFY2(store.add(&otherCategory, &error), qPrintable(error));
    QCOMPARE(store.all().size(), 2);

    // 重复 id 拒绝
    SnippetTemplate duplicateId = makeTemplate(QStringLiteral("另一个模板"),
                                               QStringLiteral("模板"),
                                               QStringLiteral("内容四"));
    duplicateId.id = first.id;
    error.clear();
    QVERIFY(!store.add(&duplicateId, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.all().size(), 2);

    // 更新：id 不合法 / 不存在 / 改成同分类同名
    SnippetTemplate invalidUpdate = makeTemplate(QStringLiteral("任意"),
                                                 QStringLiteral("模板"),
                                                 QStringLiteral("内容"));
    invalidUpdate.id = QStringLiteral("bad id!");
    error.clear();
    QVERIFY(!store.update(invalidUpdate, &error));
    QVERIFY(!error.isEmpty());

    SnippetTemplate missing = makeTemplate(QStringLiteral("不存在"),
                                           QStringLiteral("模板"),
                                           QStringLiteral("内容"));
    missing.id = QStringLiteral("missing-id");
    error.clear();
    QVERIFY(!store.update(missing, &error));
    QVERIFY(!error.isEmpty());

    SnippetTemplate renameToDup = *store.find(otherCategory.id);
    renameToDup.category = QStringLiteral("模板");
    renameToDup.name = QStringLiteral("同名模板");
    error.clear();
    QVERIFY(!store.update(renameToDup, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.find(otherCategory.id)->category, QStringLiteral("代码片段"));

    // 空名称拒绝
    SnippetTemplate emptyName = makeTemplate(QStringLiteral("  "),
                                             QStringLiteral("模板"),
                                             QStringLiteral("内容"));
    error.clear();
    QVERIFY(!store.add(&emptyName, &error));
    QVERIFY(!error.isEmpty());

    // 删除非法 id
    QVERIFY(!store.remove(QString()));
    QVERIFY(!store.remove(QStringLiteral("bad id!")));
}

void TestTemplates::storeSortsCategoriesAndAll()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    TemplateStore store(temp.filePath(QStringLiteral("templates.json")));

    QVector<SnippetTemplate> items;
    items.append(makeTemplate(QStringLiteral("b2"), QStringLiteral("beta"), QStringLiteral("c")));
    items.append(makeTemplate(QStringLiteral("a2"), QStringLiteral("alpha"), QStringLiteral("c")));
    items.append(makeTemplate(QStringLiteral("中"), QStringLiteral("中文"), QStringLiteral("c")));
    items.append(makeTemplate(QStringLiteral("a1"), QStringLiteral("alpha"), QStringLiteral("c")));
    items.append(makeTemplate(QStringLiteral("b1"), QStringLiteral("beta"), QStringLiteral("c")));

    for (SnippetTemplate& item : items) {
        QString error;
        QVERIFY2(store.add(&item, &error), qPrintable(error));
    }

    const QVector<SnippetTemplate> sorted = store.all();
    QCOMPARE(sorted.size(), 5);
    QStringList names;
    for (const SnippetTemplate& item : sorted) {
        names.append(item.name);
    }
    QCOMPARE(names, QStringList({QStringLiteral("a1"),
                                 QStringLiteral("a2"),
                                 QStringLiteral("b1"),
                                 QStringLiteral("b2"),
                                 QStringLiteral("中")}));

    QCOMPARE(store.categories(),
             QStringList({QStringLiteral("alpha"),
                          QStringLiteral("beta"),
                          QStringLiteral("中文")}));
}

void TestTemplates::storeCorruptedJsonDoesNotCrash()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("corrupt.json"));
    TemplateStore store(path);

    QVERIFY(writeRawFile(path, QByteArray("{ not valid json")));
    QVERIFY(!store.load());
    QVERIFY(store.all().isEmpty());

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":2,\"templates\":[]}").toUtf8()));
    QVERIFY(!store.load());

    QVERIFY(writeRawFile(path, QStringLiteral("[1,2,3]").toUtf8()));
    QVERIFY(!store.load());

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":1,\"templates\":{}}").toUtf8()));
    QVERIFY(!store.load());

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":1,\"templates\":null}").toUtf8()));
    QVERIFY(!store.load());

    // 部分损坏条目应被跳过，合法条目仍可加载
    const QString mixed = QStringLiteral(
        "{\"version\":1,\"templates\":["
        "{\"id\":\"bad id\",\"name\":\"坏条目\",\"category\":\"模板\",\"content\":\"c\"},"
        "{\"id\":\"ok-1\",\"name\":\"正常一\",\"category\":\"模板\",\"content\":\"内容一\"},"
        "123,"
        "{\"id\":\"ok-2\",\"name\":\"正常二\",\"category\":\"代码片段\",\"content\":\"内容二\"},"
        "{\"id\":\"ok-1\",\"name\":\"重复标识\",\"category\":\"模板\",\"content\":\"x\"}"
        "]}");
    QVERIFY(writeRawFile(path, mixed.toUtf8()));
    QVERIFY(store.load());
    QCOMPARE(store.all().size(), 2);
    QVERIFY(store.find(QStringLiteral("ok-1")) != nullptr);
    QVERIFY(store.find(QStringLiteral("ok-2")) != nullptr);
    QVERIFY(store.find(QStringLiteral("bad id")) == nullptr);

    // 空文件
    QVERIFY(writeRawFile(path, QByteArray()));
    QVERIFY(!store.load());
    QVERIFY(store.all().isEmpty());
}

void TestTemplates::expandVariablesReplacesDateTimeTitle()
{
    const QDateTime before = QDateTime::currentDateTime();
    const QString expanded = TemplateStore::expandVariables(
        QStringLiteral("日期={{date}} 时间={{time}} 标题={{title}}"),
        QStringLiteral("周报"));
    const QDateTime after = QDateTime::currentDateTime();

    const QString dateBefore = before.date().toString(QStringLiteral("yyyy-MM-dd"));
    const QString dateAfter = after.date().toString(QStringLiteral("yyyy-MM-dd"));
    QVERIFY(expanded.contains(QStringLiteral("日期=") + dateBefore)
            || expanded.contains(QStringLiteral("日期=") + dateAfter));
    QVERIFY(QRegularExpression(QStringLiteral("时间=\\d{2}:\\d{2}")).match(expanded).hasMatch());
    QVERIFY(expanded.contains(QStringLiteral("标题=周报")));
    QVERIFY(!expanded.contains(QStringLiteral("{{date}}")));
    QVERIFY(!expanded.contains(QStringLiteral("{{time}}")));
    QVERIFY(!expanded.contains(QStringLiteral("{{title}}")));

    // 不传 title 时替换为空
    QCOMPARE(TemplateStore::expandVariables(QStringLiteral("[{{title}}]")),
             QStringLiteral("[]"));
    // 无变量原样返回
    QCOMPARE(TemplateStore::expandVariables(QStringLiteral("纯文本内容")),
             QStringLiteral("纯文本内容"));
    // 空内容
    QCOMPARE(TemplateStore::expandVariables(QString()), QString());
    // 多个同名变量全部替换
    QCOMPARE(TemplateStore::expandVariables(QStringLiteral("{{title}}-{{title}}"),
                                            QStringLiteral("A")),
             QStringLiteral("A-A"));
}

void TestTemplates::dialogLoadsAndSavesEdits()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("templates.json"));
    TemplateStore store(path);
    SnippetTemplate meeting;
    SnippetTemplate review;
    QVERIFY(prepareStore(path, &store, &meeting, &review));

    TemplateDialog dialog(&store);
    QCOMPARE(dialog.objectName(), QStringLiteral("TemplateDialog"));
    QCOMPARE(dialog.width(), 720);
    QCOMPARE(dialog.height(), 480);
    dialog.refresh();

    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    QVERIFY(list != nullptr);
    QCOMPARE(list->count(), store.all().size());

    auto* nameEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateNameEdit"));
    auto* categoryEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateCategoryEdit"));
    auto* descriptionEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateDescriptionEdit"));
    auto* contentEdit = dialog.findChild<QPlainTextEdit*>(QStringLiteral("TemplateContentEdit"));
    auto* hintLabel = dialog.findChild<QLabel*>(QStringLiteral("TemplateHintLabel"));
    QVERIFY(nameEdit != nullptr);
    QVERIFY(categoryEdit != nullptr);
    QVERIFY(descriptionEdit != nullptr);
    QVERIFY(contentEdit != nullptr);
    QVERIFY(hintLabel != nullptr);
    QVERIFY(hintLabel->text().contains(QStringLiteral("{{date}}")));
    QVERIFY(contentEdit->font().styleHint() == QFont::Monospace);

    // 必备按钮存在
    QVERIFY(findButtonByText(&dialog, QStringLiteral("新建")) != nullptr);
    QVERIFY(findButtonByText(&dialog, QStringLiteral("删除")) != nullptr);
    QVERIFY(findButtonByText(&dialog, QStringLiteral("保存")) != nullptr);
    QVERIFY(findButtonByText(&dialog, QStringLiteral("插入到编辑器")) != nullptr);
    QVERIFY(findButtonByText(&dialog, QStringLiteral("关闭")) != nullptr);

    // 选中模板后加载到编辑区
    const int row = findRowByText(list, meeting.name);
    QVERIFY(row >= 0);
    list->setCurrentRow(row);
    QCOMPARE(nameEdit->text(), meeting.name);
    QCOMPARE(categoryEdit->text(), meeting.category);
    QCOMPARE(descriptionEdit->text(), meeting.description);
    QCOMPARE(contentEdit->toPlainText(), meeting.content);

    // 修改名称/内容后保存，store 与磁盘同步变化
    nameEdit->setText(QStringLiteral("会议纪要（修订）"));
    contentEdit->setPlainText(QStringLiteral("新内容 {{date}}"));
    QPushButton* saveButton = findButtonByText(&dialog, QStringLiteral("保存"));
    QVERIFY(saveButton != nullptr);
    saveButton->click();

    const SnippetTemplate* updated = store.find(meeting.id);
    QVERIFY(updated != nullptr);
    QCOMPARE(updated->name, QStringLiteral("会议纪要（修订）"));
    QCOMPARE(updated->content, QStringLiteral("新内容 {{date}}"));
    QCOMPARE(store.all().size(), 2);

    TemplateStore reloaded(path);
    QVERIFY(reloaded.load());
    const SnippetTemplate* onDisk = reloaded.find(meeting.id);
    QVERIFY(onDisk != nullptr);
    QCOMPARE(onDisk->name, QStringLiteral("会议纪要（修订）"));
    QCOMPARE(onDisk->content, QStringLiteral("新内容 {{date}}"));

    // 列表刷新后显示新名称
    QVERIFY(findRowByText(list, QStringLiteral("会议纪要（修订）")) >= 0);
}

void TestTemplates::dialogInsertExpandsVariables()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("templates.json"));
    TemplateStore store(path);
    SnippetTemplate meeting;
    SnippetTemplate review;
    QVERIFY(prepareStore(path, &store, &meeting, &review));

    TemplateDialog dialog(&store);
    dialog.refresh();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    QVERIFY(list != nullptr);
    const int row = findRowByText(list, meeting.name);
    QVERIFY(row >= 0);
    list->setCurrentRow(row);

    QSignalSpy spy(&dialog, &TemplateDialog::insertRequested);
    QVERIFY(spy.isValid());
    QPushButton* insertButton = findButtonByText(&dialog, QStringLiteral("插入到编辑器"));
    QVERIFY(insertButton != nullptr);
    insertButton->click();

    QCOMPARE(spy.count(), 1);
    const QString inserted = spy.takeFirst().at(0).toString();
    QVERIFY(inserted.contains(QRegularExpression(QStringLiteral("日期：\\d{4}-\\d{2}-\\d{2}"))));
    QVERIFY(!inserted.contains(QStringLiteral("{{date}}")));
    QVERIFY(!inserted.contains(QStringLiteral("{{time}}")));
    QVERIFY(!inserted.contains(QStringLiteral("{{title}}")));
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
}

void TestTemplates::dialogSearchFilter()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("templates.json"));
    TemplateStore store(path);
    SnippetTemplate meeting;
    SnippetTemplate review;
    QVERIFY(prepareStore(path, &store, &meeting, &review));
    SnippetTemplate todo = makeTemplate(QStringLiteral("TODO 代码片段"),
                                        QStringLiteral("代码片段"),
                                        QStringLiteral("// TODO: 待办"));
    QVERIFY(store.add(&todo));
    QVERIFY(store.save());

    TemplateDialog dialog(&store);
    dialog.refresh();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* search = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateSearch"));
    QVERIFY(list != nullptr);
    QVERIFY(search != nullptr);
    QCOMPARE(list->count(), 3);

    search->setText(QStringLiteral("Review"));
    QCOMPARE(list->count(), 1);
    QVERIFY(findRowByText(list, review.name) >= 0);

    search->setText(QStringLiteral("代码片段"));
    QCOMPARE(list->count(), 1);
    QVERIFY(findRowByText(list, todo.name) >= 0);

    search->setText(QStringLiteral("不存在的关键字"));
    QCOMPARE(list->count(), 0);

    search->clear();
    QCOMPARE(list->count(), 3);
}

void TestTemplates::dialogWorksWithEmptyStore()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("empty.json"));
    TemplateStore store(path);

    TemplateDialog dialog(&store);
    dialog.refresh();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* nameEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateNameEdit"));
    auto* categoryEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateCategoryEdit"));
    auto* descriptionEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateDescriptionEdit"));
    auto* contentEdit = dialog.findChild<QPlainTextEdit*>(QStringLiteral("TemplateContentEdit"));
    QVERIFY(list != nullptr);
    QVERIFY(nameEdit != nullptr);
    QVERIFY(categoryEdit != nullptr);
    QVERIFY(descriptionEdit != nullptr);
    QVERIFY(contentEdit != nullptr);
    QCOMPARE(list->count(), 0);

    // 空 store 仍可通过界面新建并保存
    QPushButton* newButton = findButtonByText(&dialog, QStringLiteral("新建"));
    QVERIFY(newButton != nullptr);
    newButton->click();
    nameEdit->setText(QStringLiteral("本地新模板"));
    categoryEdit->setText(QStringLiteral("模板"));
    descriptionEdit->setText(QStringLiteral("本地描述"));
    contentEdit->setPlainText(QStringLiteral("本地内容 {{date}}"));
    QPushButton* saveButton = findButtonByText(&dialog, QStringLiteral("保存"));
    QVERIFY(saveButton != nullptr);
    saveButton->click();

    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().name, QStringLiteral("本地新模板"));
    QCOMPARE(store.all().first().description, QStringLiteral("本地描述"));
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(list->count(), 1);

    TemplateStore reloaded(path);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.all().size(), 1);
    QCOMPARE(reloaded.all().first().name, QStringLiteral("本地新模板"));

    // 未传 store（nullptr）时使用内部内存存储，不崩溃
    TemplateDialog memoryDialog(nullptr);
    memoryDialog.refresh();
    auto* memoryList = memoryDialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* memoryName = memoryDialog.findChild<QLineEdit*>(QStringLiteral("TemplateNameEdit"));
    auto* memoryCategory = memoryDialog.findChild<QLineEdit*>(QStringLiteral("TemplateCategoryEdit"));
    auto* memoryContent = memoryDialog.findChild<QPlainTextEdit*>(QStringLiteral("TemplateContentEdit"));
    QVERIFY(memoryList != nullptr);
    QVERIFY(memoryName != nullptr);
    QVERIFY(memoryCategory != nullptr);
    QVERIFY(memoryContent != nullptr);
    QCOMPARE(memoryList->count(), 0);

    QPushButton* memoryNew = findButtonByText(&memoryDialog, QStringLiteral("新建"));
    QPushButton* memorySave = findButtonByText(&memoryDialog, QStringLiteral("保存"));
    QVERIFY(memoryNew != nullptr);
    QVERIFY(memorySave != nullptr);
    memoryNew->click();
    memoryName->setText(QStringLiteral("临时模板"));
    memoryCategory->setText(QStringLiteral("模板"));
    memoryContent->setPlainText(QStringLiteral("临时内容"));
    memorySave->click();
    QCOMPARE(memoryList->count(), 1);
}

void TestTemplates::dialogShareExportSelectedAndAll()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString storePath = temp.filePath(QStringLiteral("templates.json"));
    TemplateStore store(storePath);
    SnippetTemplate meeting;
    SnippetTemplate review;
    QVERIFY(prepareStore(storePath, &store, &meeting, &review));

    TemplateDialog dialog(&store);
    dialog.refresh();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* statusLabel = dialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    auto* importButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateImportButton"));
    auto* exportButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateExportButton"));
    QVERIFY(list != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(importButton != nullptr);
    QVERIFY(exportButton != nullptr);
    QCOMPARE(importButton->text(), QStringLiteral("导入分享包…"));
    QCOMPARE(exportButton->text(), QStringLiteral("导出分享包…"));
    QVERIFY(!importButton->accessibleName().isEmpty());
    QVERIFY(!exportButton->accessibleName().isEmpty());
    QVERIFY(!importButton->toolTip().isEmpty());
    QVERIFY(!exportButton->toolTip().isEmpty());
    QVERIFY(findButtonByText(&dialog, QStringLiteral("导入分享包…")) == importButton);
    QVERIFY(findButtonByText(&dialog, QStringLiteral("导出分享包…")) == exportButton);

    // 导出当前选中模板
    const int row = findRowByText(list, meeting.name);
    QVERIFY(row >= 0);
    list->setCurrentRow(row);

    // 可选离屏截图核验：亮/暗主题下的对话框视觉与按钮布局
    const QString shotDir = qEnvironmentVariable("QINGMO_KUI_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QDir().mkpath(shotDir);
        dialog.show();
        const QString oldQss = qApp->styleSheet();
        for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
            const Theme theme = makeThemeById(themeId);
            qApp->setStyleSheet(theme.appStyleSheet());
            QCoreApplication::processEvents();
            const QPixmap shot = dialog.grab();
            QVERIFY(!shot.isNull());
            const QString shotPath = QDir(shotDir).filePath(
                QStringLiteral("template_%1.png").arg(themeId));
            QVERIFY2(shot.save(shotPath), qPrintable(shotPath));
        }
        qApp->setStyleSheet(oldQss);
        dialog.hide();
    }

    QString error = QStringLiteral("旧错误");
    const QString selectedPath = temp.filePath(QStringLiteral("share/selected.qingmo-template"));
    QVERIFY2(dialog.exportShareToFile(selectedPath, true, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(selectedPath));
    TemplateSharePackage selectedPkg;
    QVERIFY2(TemplateStore::parseSharePackageFile(selectedPath, &selectedPkg, &error),
             qPrintable(error));
    QCOMPARE(selectedPkg.templates.size(), 1);
    QCOMPARE(selectedPkg.templates.at(0).name, meeting.name);
    QCOMPARE(selectedPkg.templates.at(0).content, meeting.content);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已导出")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("1")));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("info"));

    // 显式导出全部模板
    const QString allPath = temp.filePath(QStringLiteral("share/all.qingmo-template"));
    error = QStringLiteral("旧错误");
    QVERIFY2(dialog.exportShareToFile(allPath, false, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    TemplateSharePackage allPkg;
    QVERIFY2(TemplateStore::parseSharePackageFile(allPath, &allPkg, &error), qPrintable(error));
    QCOMPARE(allPkg.templates.size(), 2);
    QSet<QString> exportedNames;
    for (const TemplateShareItem& item : allPkg.templates) {
        exportedNames.insert(item.name);
    }
    QVERIFY(exportedNames.contains(meeting.name));
    QVERIFY(exportedNames.contains(review.name));
    QVERIFY(statusLabel->text().contains(QStringLiteral("2")));

    // 无选中（新建草稿状态）时 selectedOnly 导出全部
    QPushButton* newButton = findButtonByText(&dialog, QStringLiteral("新建"));
    QVERIFY(newButton != nullptr);
    newButton->click();
    const QString noSelPath = temp.filePath(QStringLiteral("share/whole.qingmo-template"));
    error = QStringLiteral("旧错误");
    QVERIFY2(dialog.exportShareToFile(noSelPath, true, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    TemplateSharePackage noSelPkg;
    QVERIFY2(TemplateStore::parseSharePackageFile(noSelPath, &noSelPkg, &error),
             qPrintable(error));
    QCOMPARE(noSelPkg.templates.size(), 2);

    // 目标路径为目录 -> 导出失败并显示错误色调
    error = QStringLiteral("旧错误");
    QVERIFY(!dialog.exportShareToFile(temp.path(), false, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(!statusLabel->text().isEmpty());

    // 空存储导出失败
    TemplateStore emptyStore(temp.filePath(QStringLiteral("empty/templates.json")));
    TemplateDialog emptyDialog(&emptyStore);
    auto* emptyStatus = emptyDialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(emptyStatus != nullptr);
    error = QStringLiteral("旧错误");
    QVERIFY(!emptyDialog.exportShareToFile(temp.filePath(QStringLiteral("empty/out.qingmo-template")),
                                           true, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("没有可导出")));
    QVERIFY(emptyStatus->text().contains(QStringLiteral("没有可导出")));
    QVERIFY(!QFileInfo::exists(temp.filePath(QStringLiteral("empty/out.qingmo-template"))));
}

void TestTemplates::dialogShareImportPoliciesAndErrors()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    // 构造包含会议纪要模板 + 代码 Review 模板的分享包
    const QString srcPath = temp.filePath(QStringLiteral("src/templates.json"));
    TemplateStore src(srcPath);
    SnippetTemplate meeting;
    SnippetTemplate review;
    QVERIFY(prepareStore(srcPath, &src, &meeting, &review));
    const QString pkgPath = temp.filePath(QStringLiteral("share/pkg.qingmo-template"));
    QString error;
    QVERIFY2(src.exportSharePackageToFile(pkgPath, QStringList(), &error), qPrintable(error));
    QVERIFY(error.isEmpty());

    // Rename：同名模板重命名后导入
    const QString dstPath = temp.filePath(QStringLiteral("dst/templates.json"));
    TemplateStore dst(dstPath);
    SnippetTemplate local = makeTemplate(meeting.name, meeting.category, QStringLiteral("本地旧内容"));
    local.id = QStringLiteral("local-meeting");
    local.description = QStringLiteral("本地描述");
    QVERIFY2(dst.add(&local, &error), qPrintable(error));
    QVERIFY(dst.save());

    TemplateDialog dialog(&dst);
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* statusLabel = dialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(list != nullptr);
    QVERIFY(statusLabel != nullptr);
    QCOMPARE(list->count(), 1);

    error = QStringLiteral("旧错误");
    TemplateImportResult result = dialog.importShareFromFile(
        pkgPath, TemplateImportConflictPolicy::Rename, &error);
    QVERIFY2(result.ok, qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(result.error.isEmpty());
    QCOMPARE(result.imported, 2);
    QCOMPARE(result.renamed, 1);
    QCOMPARE(result.overwritten, 0);
    QCOMPARE(result.skipped, 0);
    QCOMPARE(dst.all().size(), 3);
    QVERIFY(dst.find(QStringLiteral("local-meeting")) != nullptr);
    QCOMPARE(dst.find(QStringLiteral("local-meeting"))->content, QStringLiteral("本地旧内容"));
    QVERIFY(hasTemplateNamed(dst, QStringLiteral("会议纪要模板 (2)")));
    QCOMPARE(templateNamed(dst, QStringLiteral("会议纪要模板 (2)")).content, meeting.content);
    QVERIFY(hasTemplateNamed(dst, review.name));
    QCOMPARE(list->count(), 3);
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("info"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("导入完成")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("导入 2")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("重命名 1")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("覆盖 0")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("跳过 0")));
    TemplateStore dstReload(dstPath);
    QVERIFY(dstReload.load());
    QCOMPARE(dstReload.all().size(), 3);
    QVERIFY(hasTemplateNamed(dstReload, QStringLiteral("会议纪要模板 (2)")));

    // Skip：同名跳过，本地模板保持不变
    const QString skipPath = temp.filePath(QStringLiteral("skip/templates.json"));
    TemplateStore skipStore(skipPath);
    SnippetTemplate skipLocal = makeTemplate(meeting.name, meeting.category, QStringLiteral("跳过保留"));
    skipLocal.id = QStringLiteral("skip-local");
    QVERIFY2(skipStore.add(&skipLocal, &error), qPrintable(error));
    QVERIFY(skipStore.save());
    TemplateDialog skipDialog(&skipStore);
    auto* skipList = skipDialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* skipStatus = skipDialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(skipList != nullptr);
    QVERIFY(skipStatus != nullptr);
    error = QStringLiteral("旧错误");
    result = skipDialog.importShareFromFile(pkgPath, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY2(result.ok, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(result.imported, 1);
    QCOMPARE(result.renamed, 0);
    QCOMPARE(result.overwritten, 0);
    QCOMPARE(result.skipped, 1);
    QCOMPARE(skipStore.all().size(), 2);
    QCOMPARE(skipStore.find(QStringLiteral("skip-local"))->content, QStringLiteral("跳过保留"));
    QVERIFY(hasTemplateNamed(skipStore, review.name));
    QCOMPARE(skipList->count(), 2);
    QVERIFY(skipStatus->text().contains(QStringLiteral("跳过 1")));
    TemplateStore skipReload(skipPath);
    QVERIFY(skipReload.load());
    QCOMPARE(skipReload.all().size(), 2);

    // Overwrite：覆盖同名模板并保留原 id
    const QString overPath = temp.filePath(QStringLiteral("overwrite/templates.json"));
    TemplateStore overStore(overPath);
    SnippetTemplate overLocal = makeTemplate(meeting.name, meeting.category, QStringLiteral("覆盖前内容"));
    overLocal.id = QStringLiteral("over-local");
    overLocal.description = QStringLiteral("旧描述");
    overLocal.updatedAtMs = 12345;
    QVERIFY2(overStore.add(&overLocal, &error), qPrintable(error));
    QVERIFY(overStore.save());
    TemplateDialog overDialog(&overStore);
    auto* overStatus = overDialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(overStatus != nullptr);
    error = QStringLiteral("旧错误");
    result = overDialog.importShareFromFile(pkgPath, TemplateImportConflictPolicy::Overwrite, &error);
    QVERIFY2(result.ok, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(result.imported, 1);
    QCOMPARE(result.renamed, 0);
    QCOMPARE(result.overwritten, 1);
    QCOMPARE(result.skipped, 0);
    QCOMPARE(overStore.all().size(), 2);
    const SnippetTemplate* overwritten = overStore.find(QStringLiteral("over-local"));
    QVERIFY(overwritten != nullptr);
    QCOMPARE(overwritten->content, meeting.content);
    QCOMPARE(overwritten->description, meeting.description);
    QVERIFY(overwritten->updatedAtMs > 12345);
    QVERIFY(hasTemplateNamed(overStore, review.name));
    QVERIFY(overStatus->text().contains(QStringLiteral("覆盖 1")));
    TemplateStore overReload(overPath);
    QVERIFY(overReload.load());
    QCOMPARE(overReload.all().size(), 2);
    QCOMPARE(overReload.find(QStringLiteral("over-local"))->content, meeting.content);

    // 非法文件 / 缺失文件：返回错误、状态提示错误，不改变存储与列表
    const QString invalidPath = temp.filePath(QStringLiteral("invalid.qingmo-template"));
    QVERIFY(writeRawFile(invalidPath, QByteArray("{ broken json")));
    const int beforeCount = dst.all().size();
    const int beforeList = list->count();
    error = QStringLiteral("旧错误");
    result = dialog.importShareFromFile(invalidPath, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(dst.all().size(), beforeCount);
    QCOMPARE(list->count(), beforeList);
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(!statusLabel->text().isEmpty());

    error = QStringLiteral("旧错误");
    result = dialog.importShareFromFile(temp.filePath(QStringLiteral("missing.qingmo-template")),
                                        TemplateImportConflictPolicy::Skip, &error);
    QVERIFY(!result.ok);
    QVERIFY(!error.isEmpty());
    QCOMPARE(dst.all().size(), beforeCount);
    QCOMPARE(list->count(), beforeList);
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));

    // 落盘失败：回滚内存状态并提示错误
    const QString blocker = temp.filePath(QStringLiteral("blocker-file"));
    QVERIFY(writeRawFile(blocker, QByteArray("x")));
    TemplateStore badStore(blocker + QStringLiteral("/templates.json"));
    SnippetTemplate keep = makeTemplate(QStringLiteral("本地保留模板"),
                                        QStringLiteral("模板"),
                                        QStringLiteral("保留内容"));
    keep.id = QStringLiteral("keep-local");
    error.clear();
    QVERIFY2(badStore.add(&keep, &error), qPrintable(error));
    TemplateDialog badDialog(&badStore);
    auto* badList = badDialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* badStatus = badDialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    QVERIFY(badList != nullptr);
    QVERIFY(badStatus != nullptr);
    QCOMPARE(badList->count(), 1);
    error = QStringLiteral("旧错误");
    result = badDialog.importShareFromFile(pkgPath, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY(!result.ok);
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("失败")));
    QCOMPARE(badStore.all().size(), 1);
    QCOMPARE(badStore.all().first().id, QStringLiteral("keep-local"));
    QCOMPARE(badStore.all().first().content, QStringLiteral("保留内容"));
    QCOMPARE(badList->count(), 1);
    QCOMPARE(badStatus->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(badStatus->text().contains(QStringLiteral("失败")));
}

void TestTemplates::dialogSaveDeleteFailuresAndValidation()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString blocker = temp.filePath(QStringLiteral("blocker-file"));
    QVERIFY(writeRawFile(blocker, QByteArray("x")));
    TemplateStore store(blocker + QStringLiteral("/templates.json"));
    SnippetTemplate local = makeTemplate(QStringLiteral("本地模板"),
                                         QStringLiteral("模板"),
                                         QStringLiteral("原内容"));
    local.id = QStringLiteral("keep-local");
    QString error;
    QVERIFY2(store.add(&local, &error), qPrintable(error));

    TemplateDialog dialog(&store);
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
    auto* statusLabel = dialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
    auto* nameEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateNameEdit"));
    auto* categoryEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateCategoryEdit"));
    auto* contentEdit = dialog.findChild<QPlainTextEdit*>(QStringLiteral("TemplateContentEdit"));
    QPushButton* newButton = findButtonByText(&dialog, QStringLiteral("新建"));
    QPushButton* deleteButton = findButtonByText(&dialog, QStringLiteral("删除"));
    QPushButton* saveButton = findButtonByText(&dialog, QStringLiteral("保存"));
    QVERIFY(list != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(nameEdit != nullptr);
    QVERIFY(categoryEdit != nullptr);
    QVERIFY(contentEdit != nullptr);
    QVERIFY(newButton != nullptr);
    QVERIFY(deleteButton != nullptr);
    QVERIFY(saveButton != nullptr);
    QCOMPARE(list->count(), 1);

    // 可访问性与提示契约
    QVERIFY(!dialog.accessibleName().isEmpty());
    QVERIFY(!list->accessibleName().isEmpty());
    QVERIFY(!nameEdit->accessibleName().isEmpty());
    QVERIFY(!categoryEdit->accessibleName().isEmpty());
    QVERIFY(!contentEdit->accessibleName().isEmpty());
    QVERIFY(!statusLabel->accessibleName().isEmpty());
    for (QPushButton* button : {newButton, deleteButton, saveButton}) {
        QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!button->toolTip().isEmpty());
    }

    // 修改已有模板但写盘失败：内存更新，状态显示错误色调
    contentEdit->setPlainText(QStringLiteral("修改后内容"));
    saveButton->click();
    const SnippetTemplate* updated = store.find(QStringLiteral("keep-local"));
    QVERIFY(updated != nullptr);
    QCOMPARE(updated->content, QStringLiteral("修改后内容"));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("写入文件失败")));

    // 空名称保存失败：不新增模板并显示错误
    newButton->click();
    contentEdit->setPlainText(QStringLiteral("无名内容"));
    saveButton->click();
    QVERIFY(statusLabel->text().contains(QStringLiteral("不能为空")));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(list->count(), 1);

    // 同分类重名新建失败：已有模板保持不变
    newButton->click();
    nameEdit->setText(QStringLiteral("本地模板"));
    categoryEdit->setText(QStringLiteral("模板"));
    contentEdit->setPlainText(QStringLiteral("重复内容"));
    saveButton->click();
    QVERIFY(statusLabel->text().contains(QStringLiteral("已存在")));
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(list->count(), 1);
    QCOMPARE(store.find(QStringLiteral("keep-local"))->content, QStringLiteral("修改后内容"));

    // 删除确认后写盘失败：内存移除并提示错误
    dialog.refresh();
    QCOMPARE(list->count(), 1);
    list->setCurrentRow(0);
    QTimer driver;
    driver.setInterval(30);
    int attempts = 0;
    bool clickedYes = false;
    QObject::connect(&driver, &QTimer::timeout, &dialog, [&]() {
        ++attempts;
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) {
            if (attempts > 120) {
                if (QWidget* modal = QApplication::activeModalWidget()) {
                    modal->close();
                }
                driver.stop();
            }
            return;
        }
        if (QAbstractButton* yes = box->button(QMessageBox::Yes)) {
            clickedYes = true;
            yes->click();
            driver.stop();
        }
    });
    driver.start();
    deleteButton->click();
    driver.stop();
    QVERIFY(clickedYes);
    QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("error"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("写入模板文件失败")));
    QCOMPARE(store.all().size(), 0);
    QCOMPARE(list->count(), 0);
}

void TestTemplates::dialogImportButtonConflictPolicyFlow()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString srcPath = temp.filePath(QStringLiteral("src/templates.json"));
    TemplateStore src(srcPath);
    SnippetTemplate meeting;
    SnippetTemplate review;
    QVERIFY(prepareStore(srcPath, &src, &meeting, &review));
    const QString pkgPath = temp.filePath(QStringLiteral("share/pkg.qingmo-template"));
    QString error;
    QVERIFY2(src.exportSharePackageToFile(pkgPath, QStringList(), &error), qPrintable(error));
    QVERIFY(error.isEmpty());

    // 驱动「导入分享包…」按钮：文件选择框选包，确认框按文本点冲突策略/取消按钮
    auto runImportWithChoice = [&](TemplateDialog* dlg, const QString& path, const QString& choiceText) {
        auto* importButton = dlg->findChild<QPushButton*>(QStringLiteral("TemplateImportButton"));
        if (!importButton) {
            return false;
        }
        bool pickedFile = false;
        bool chose = false;
        QTimer driver;
        driver.setInterval(20);
        int attempts = 0;
        int stage = 0;
        QObject::connect(&driver, &QTimer::timeout, dlg, [&]() {
            ++attempts;
            if (attempts > 250) {
                QWidget* modal = QApplication::activeModalWidget();
                qWarning() << "runImportWithChoice timeout stage" << stage
                           << "active" << (modal ? modal->metaObject()->className() : "null");
                if (modal) {
                    modal->close();
                }
                driver.stop();
                return;
            }
            if (stage == 0) {
                auto* fileDialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
                if (!fileDialog) {
                    return;
                }
                const QFileInfo info(path);
                fileDialog->setDirectory(info.absolutePath());
                fileDialog->selectFile(info.fileName());
                stage = 1;
                return;
            }
            if (stage == 1) {
                auto* fileDialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
                if (!fileDialog) {
                    return;
                }
                const QFileInfo info(path);
                auto* fileNameEdit = fileDialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
                QDialogButtonBox* buttonBox = fileDialog->findChild<QDialogButtonBox*>();
                QPushButton* openButton = buttonBox ? buttonBox->button(QDialogButtonBox::Open)
                                                    : nullptr;
                if (!openButton && buttonBox) {
                    for (QAbstractButton* button : buttonBox->buttons()) {
                        if (buttonBox->buttonRole(button) == QDialogButtonBox::AcceptRole) {
                            openButton = qobject_cast<QPushButton*>(button);
                            break;
                        }
                    }
                }
                if (fileNameEdit && openButton) {
                    fileNameEdit->setText(info.fileName());
                    pickedFile = true;
                    openButton->click();
                } else {
                    // 回退：若非原生对话框控件结构不同，仍尝试直接确认选中文件
                    fileDialog->selectFile(info.fileName());
                    pickedFile = true;
                    static_cast<QDialog*>(fileDialog)->accept();
                }
                stage = 2;
                return;
            }
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) {
                return;
            }
            const QList<QAbstractButton*> buttons = box->buttons();
            for (QAbstractButton* button : buttons) {
                if (button && button->text() == choiceText) {
                    chose = true;
                    button->click();
                    driver.stop();
                    return;
                }
            }
            QStringList texts;
            for (QAbstractButton* button : buttons) {
                if (button) {
                    texts.append(button->text());
                }
            }
            qWarning() << "runImportWithChoice buttons not matched" << choiceText << "have" << texts;
            box->close();
            driver.stop();
        });
        driver.start();
        importButton->click();
        driver.stop();
        return pickedFile && chose;
    };

    struct ImportCase {
        QString dirName;
        QString choiceText;
        QString expectedStatus;
        int expectedCount;
        bool expectRenamedCopy;
        bool expectOverwritten;
    };
    const QVector<ImportCase> cases = {
        {QStringLiteral("rename"), QStringLiteral("重命名冲突（推荐）"),
         QStringLiteral("重命名 1"), 3, true, false},
        {QStringLiteral("skip"), QStringLiteral("跳过同名"),
         QStringLiteral("跳过 1"), 2, false, false},
        {QStringLiteral("overwrite"), QStringLiteral("覆盖同名"),
         QStringLiteral("覆盖 1"), 2, false, true}
    };
    for (const ImportCase& item : cases) {
        const QString storePath = temp.filePath(item.dirName + QStringLiteral("/templates.json"));
        TemplateStore store(storePath);
        SnippetTemplate local = makeTemplate(meeting.name, meeting.category,
                                             QStringLiteral("本地内容"));
        local.id = QStringLiteral("local-meeting");
        QString addError;
        QVERIFY2(store.add(&local, &addError), qPrintable(addError));
        QVERIFY(store.save());

        TemplateDialog dialog(&store);
        dialog.show();
        QCoreApplication::processEvents();
        auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
        auto* statusLabel = dialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
        QVERIFY(list != nullptr);
        QVERIFY(statusLabel != nullptr);
        QCOMPARE(list->count(), 1);

        QVERIFY2(runImportWithChoice(&dialog, pkgPath, item.choiceText),
                 qPrintable(QStringLiteral("冲突策略按钮未响应：%1").arg(item.choiceText)));
        QCOMPARE(statusLabel->property("tone").toString(), QStringLiteral("info"));
        QVERIFY2(statusLabel->text().contains(item.expectedStatus),
                 qPrintable(statusLabel->text()));
        QCOMPARE(store.all().size(), item.expectedCount);
        QCOMPARE(list->count(), item.expectedCount);
        QVERIFY(hasTemplateNamed(store, review.name));
        if (item.expectRenamedCopy) {
            QVERIFY(hasTemplateNamed(store, QStringLiteral("会议纪要模板 (2)")));
        }
        const SnippetTemplate* localAfter = store.find(QStringLiteral("local-meeting"));
        QVERIFY(localAfter != nullptr);
        if (item.expectOverwritten) {
            QCOMPARE(localAfter->content, meeting.content);
        } else {
            QCOMPARE(localAfter->content, QStringLiteral("本地内容"));
        }
        TemplateStore reloaded(storePath);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.all().size(), item.expectedCount);

        // 再次导入但在冲突选择框点“取消”：存储、列表与状态保持不变
        const int beforeCount = store.all().size();
        const QString beforeStatus = statusLabel->text();
        QVERIFY2(runImportWithChoice(&dialog, pkgPath, QStringLiteral("取消")),
                 qPrintable(QStringLiteral("取消按钮未响应")));
        QCOMPARE(store.all().size(), beforeCount);
        QCOMPARE(list->count(), beforeCount);
        QCOMPARE(statusLabel->text(), beforeStatus);
        dialog.hide();
    }
}

void TestTemplates::sharePackageExportAndImportSkip()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString srcPath = temp.filePath(QStringLiteral("src/templates.json"));
    TemplateStore src(srcPath);

    SnippetTemplate meeting = makeTemplate(QStringLiteral("会议纪要"),
                                           QStringLiteral("模板"),
                                           QStringLiteral("# {{title}}\n日期：{{date}} {{time}}"));
    meeting.id = QStringLiteral("tpl-meeting");
    meeting.description = QStringLiteral("记录会议");
    SnippetTemplate todo = makeTemplate(QStringLiteral("TODO"),
                                        QStringLiteral("代码片段"),
                                        QStringLiteral("// {{date}} {{owner}}"));
    todo.id = QStringLiteral("tpl-todo");
    todo.description.clear();
    QString error = QStringLiteral("旧错误");
    QVERIFY2(src.add(&meeting, &error), qPrintable(error));
    QVERIFY2(src.add(&todo, &error), qPrintable(error));
    QVERIFY(src.save());

    error = QStringLiteral("旧错误");
    const QByteArray pkg = src.exportSharePackage(QStringList(), &error);
    QVERIFY2(!pkg.isEmpty(), qPrintable(error));
    QVERIFY(error.isEmpty());

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(pkg, &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QStringLiteral("format")).toString(), QStringLiteral("qingmo-template"));
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    const QJsonValue exportedAtValue = root.value(QStringLiteral("exportedAt"));
    QVERIFY(exportedAtValue.isString());
    const QString exportedAt = exportedAtValue.toString();
    QVERIFY(QDateTime::fromString(exportedAt, Qt::ISODateWithMs).isValid()
            || QDateTime::fromString(exportedAt, Qt::ISODate).isValid());

    const QJsonArray templatesValue = root.value(QStringLiteral("templates")).toArray();
    QCOMPARE(templatesValue.size(), 2);
    QMap<QString, QJsonObject> byName;
    for (const QJsonValue& value : templatesValue) {
        QVERIFY(value.isObject());
        const QJsonObject obj = value.toObject();
        QVERIFY(!obj.contains(QStringLiteral("id")));
        QVERIFY(obj.value(QStringLiteral("variables")).isArray());
        byName.insert(obj.value(QStringLiteral("name")).toString(), obj);
    }
    QVERIFY(byName.contains(QStringLiteral("会议纪要")));
    QVERIFY(byName.contains(QStringLiteral("TODO")));
    const QJsonObject meetingObj = byName.value(QStringLiteral("会议纪要"));
    QCOMPARE(meetingObj.value(QStringLiteral("category")).toString(), QStringLiteral("模板"));
    QCOMPARE(meetingObj.value(QStringLiteral("description")).toString(), QStringLiteral("记录会议"));
    QCOMPARE(meetingObj.value(QStringLiteral("content")).toString(), meeting.content);
    const QJsonArray meetingVars = meetingObj.value(QStringLiteral("variables")).toArray();
    QCOMPARE(meetingVars.size(), 3);
    QCOMPARE(meetingVars.at(0).toString(), QStringLiteral("title"));
    QCOMPARE(meetingVars.at(1).toString(), QStringLiteral("date"));
    QCOMPARE(meetingVars.at(2).toString(), QStringLiteral("time"));
    const QJsonObject todoObj = byName.value(QStringLiteral("TODO"));
    QCOMPARE(todoObj.value(QStringLiteral("category")).toString(), QStringLiteral("代码片段"));
    QCOMPARE(todoObj.value(QStringLiteral("description")).toString(), QString());
    const QJsonArray todoVars = todoObj.value(QStringLiteral("variables")).toArray();
    QCOMPARE(todoVars.size(), 2);
    QCOMPARE(todoVars.at(0).toString(), QStringLiteral("date"));
    QCOMPARE(todoVars.at(1).toString(), QStringLiteral("owner"));

    // 指定 id 导出 + 重复 id 只导出一次
    error = QStringLiteral("旧错误");
    const QByteArray selected = src.exportSharePackage(QStringList() << QStringLiteral("tpl-meeting"),
                                                       &error);
    QVERIFY2(!selected.isEmpty(), qPrintable(error));
    QVERIFY(error.isEmpty());
    const QJsonArray selectedTemplates = QJsonDocument::fromJson(selected)
                                             .object()
                                             .value(QStringLiteral("templates"))
                                             .toArray();
    QCOMPARE(selectedTemplates.size(), 1);
    QCOMPARE(selectedTemplates.at(0).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("会议纪要"));
    const QByteArray repeated = src.exportSharePackage(
        QStringList() << QStringLiteral("tpl-meeting") << QStringLiteral("tpl-meeting"), &error);
    QCOMPARE(QJsonDocument::fromJson(repeated)
                 .object()
                 .value(QStringLiteral("templates"))
                 .toArray()
                 .size(),
             1);

    // 导出错误情况
    error = QStringLiteral("旧错误");
    QVERIFY(src.exportSharePackage(QStringList() << QStringLiteral("missing-id"), &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("未找到")));
    error = QStringLiteral("旧错误");
    QVERIFY(src.exportSharePackage(QStringList() << QStringLiteral("bad id!"), &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("不合法")));
    TemplateStore emptyStore(temp.filePath(QStringLiteral("empty.json")));
    error = QStringLiteral("旧错误");
    QVERIFY(emptyStore.exportSharePackage(QStringList(), &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("没有可导出")));

    // 导入空存储：Skip 无冲突
    const QString dstPath = temp.filePath(QStringLiteral("dst/templates.json"));
    TemplateStore dst(dstPath);
    error = QStringLiteral("旧错误");
    TemplateImportResult imported = dst.importSharePackage(
        pkg, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY2(imported.ok, qPrintable(error));
    QVERIFY(imported.error.isEmpty());
    QVERIFY(error.isEmpty());
    QCOMPARE(imported.imported, 2);
    QCOMPARE(imported.renamed, 0);
    QCOMPARE(imported.overwritten, 0);
    QCOMPARE(imported.skipped, 0);
    QVERIFY(imported.warnings.isEmpty());
    QCOMPARE(dst.all().size(), 2);
    const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9_-]+$"));
    QSet<QString> ids;
    for (const SnippetTemplate& item : dst.all()) {
        QVERIFY(idPattern.match(item.id).hasMatch());
        QVERIFY(!ids.contains(item.id));
        ids.insert(item.id);
        QVERIFY(item.updatedAtMs > 0);
        if (item.name == QStringLiteral("会议纪要")) {
            QCOMPARE(item.category, QStringLiteral("模板"));
            QCOMPARE(item.description, QStringLiteral("记录会议"));
            QCOMPARE(item.content, meeting.content);
        } else if (item.name == QStringLiteral("TODO")) {
            QCOMPARE(item.category, QStringLiteral("代码片段"));
            QCOMPARE(item.description, QString());
            QCOMPARE(item.content, todo.content);
        } else {
            QFAIL("导入出现意外模板名称");
        }
    }
    QVERIFY(dst.save());
    TemplateStore dstReload(dstPath);
    QVERIFY(dstReload.load());
    QCOMPARE(dstReload.all().size(), 2);

    // 再次导入（Skip）：同名全部跳过，原模板不变
    error = QStringLiteral("旧错误");
    imported = dst.importSharePackage(pkg, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY(imported.ok);
    QVERIFY(imported.error.isEmpty());
    QVERIFY(error.isEmpty());
    QCOMPARE(imported.imported, 0);
    QCOMPARE(imported.skipped, 2);
    QCOMPARE(imported.renamed, 0);
    QCOMPARE(imported.overwritten, 0);
    QCOMPARE(imported.warnings.size(), 2);
    QCOMPARE(dst.all().size(), 2);
}

void TestTemplates::sharePackageImportRenameAndOverwrite()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    // 准备待分享包：周报（模板）+ 独有（代码片段）
    TemplateStore src(temp.filePath(QStringLiteral("src/templates.json")));
    SnippetTemplate report = makeTemplate(QStringLiteral("周报"),
                                          QStringLiteral("模板"),
                                          QStringLiteral("新周报 {{date}}"));
    report.description = QStringLiteral("新描述");
    SnippetTemplate unique = makeTemplate(QStringLiteral("独有"),
                                          QStringLiteral("代码片段"),
                                          QStringLiteral("独有内容"));
    unique.description = QStringLiteral("独有描述");
    QString error;
    QVERIFY2(src.add(&report, &error), qPrintable(error));
    QVERIFY2(src.add(&unique, &error), qPrintable(error));
    const QByteArray pkg = src.exportSharePackage(QStringList(), &error);
    QVERIFY2(!pkg.isEmpty(), qPrintable(error));

    // Rename：冲突追加 (2)、(3) 序号，不覆盖本地模板
    TemplateStore renameStore(temp.filePath(QStringLiteral("rename/templates.json")));
    SnippetTemplate local = makeTemplate(QStringLiteral("周报"),
                                         QStringLiteral("模板"),
                                         QStringLiteral("旧周报"));
    local.id = QStringLiteral("local-report");
    local.description = QStringLiteral("旧描述");
    QVERIFY2(renameStore.add(&local, &error), qPrintable(error));

    error = QStringLiteral("旧错误");
    TemplateImportResult result = renameStore.importSharePackage(
        pkg, TemplateImportConflictPolicy::Rename, &error);
    QVERIFY2(result.ok, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(result.imported, 2);
    QCOMPARE(result.renamed, 1);
    QCOMPARE(result.overwritten, 0);
    QCOMPARE(result.skipped, 0);
    QCOMPARE(result.warnings.size(), 1);
    QVERIFY(result.warnings.at(0).contains(QStringLiteral("重命名")));
    QCOMPARE(renameStore.all().size(), 3);
    QVERIFY(renameStore.find(QStringLiteral("local-report")) != nullptr);
    QCOMPARE(renameStore.find(QStringLiteral("local-report"))->content, QStringLiteral("旧周报"));
    QVERIFY(hasTemplateNamed(renameStore, QStringLiteral("周报 (2)")));
    const SnippetTemplate renamed = templateNamed(renameStore, QStringLiteral("周报 (2)"));
    QCOMPARE(renamed.category, QStringLiteral("模板"));
    QCOMPARE(renamed.content, QStringLiteral("新周报 {{date}}"));
    QCOMPARE(renamed.description, QStringLiteral("新描述"));
    QVERIFY(hasTemplateNamed(renameStore, QStringLiteral("独有")));
    const SnippetTemplate uniqueAdded = templateNamed(renameStore, QStringLiteral("独有"));
    QCOMPARE(uniqueAdded.category, QStringLiteral("代码片段"));

    // 再次以 Rename 导入同一包：继续递增序号 (3) / (2)
    error = QStringLiteral("旧错误");
    result = renameStore.importSharePackage(pkg, TemplateImportConflictPolicy::Rename, &error);
    QVERIFY(result.ok);
    QCOMPARE(result.imported, 2);
    QCOMPARE(result.renamed, 2);
    QCOMPARE(result.overwritten, 0);
    QCOMPARE(result.skipped, 0);
    QCOMPARE(renameStore.all().size(), 5);
    QVERIFY(hasTemplateNamed(renameStore, QStringLiteral("周报 (3)")));
    QVERIFY(hasTemplateNamed(renameStore, QStringLiteral("独有 (2)")));
    QSet<QString> renameIds;
    for (const SnippetTemplate& item : renameStore.all()) {
        QVERIFY(!renameIds.contains(item.id));
        renameIds.insert(item.id);
    }

    // Overwrite：保留原 id，更新描述与正文及时间戳，其余新增
    TemplateStore overwriteStore(temp.filePath(QStringLiteral("overwrite/templates.json")));
    SnippetTemplate existing = makeTemplate(QStringLiteral("周报"),
                                            QStringLiteral("模板"),
                                            QStringLiteral("旧周报"));
    existing.id = QStringLiteral("local-report");
    existing.description = QStringLiteral("旧描述");
    existing.updatedAtMs = 12345;
    QVERIFY2(overwriteStore.add(&existing, &error), qPrintable(error));
    error = QStringLiteral("旧错误");
    result = overwriteStore.importSharePackage(pkg, TemplateImportConflictPolicy::Overwrite,
                                               &error);
    QVERIFY2(result.ok, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(result.imported, 1);
    QCOMPARE(result.renamed, 0);
    QCOMPARE(result.overwritten, 1);
    QCOMPARE(result.skipped, 0);
    QCOMPARE(overwriteStore.all().size(), 2);
    const SnippetTemplate* overwritten = overwriteStore.find(QStringLiteral("local-report"));
    QVERIFY(overwritten != nullptr);
    QCOMPARE(overwritten->name, QStringLiteral("周报"));
    QCOMPARE(overwritten->content, QStringLiteral("新周报 {{date}}"));
    QCOMPARE(overwritten->description, QStringLiteral("新描述"));
    QVERIFY(overwritten->updatedAtMs > 12345);
    QVERIFY(hasTemplateNamed(overwriteStore, QStringLiteral("独有")));
    QVERIFY(overwriteStore.save());
    TemplateStore overwriteReload(temp.filePath(QStringLiteral("overwrite/templates.json")));
    QVERIFY(overwriteReload.load());
    QCOMPARE(overwriteReload.all().size(), 2);
    QVERIFY(overwriteReload.find(QStringLiteral("local-report")) != nullptr);
    QCOMPARE(overwriteReload.find(QStringLiteral("local-report"))->content,
             QStringLiteral("新周报 {{date}}"));

    // Skip 混合场景：一个冲突跳过，一个新模板导入
    TemplateStore skipStore(temp.filePath(QStringLiteral("skip/templates.json")));
    SnippetTemplate onlyConflict = makeTemplate(QStringLiteral("周报"),
                                                QStringLiteral("模板"),
                                                QStringLiteral("旧周报"));
    onlyConflict.id = QStringLiteral("local-report");
    QVERIFY2(skipStore.add(&onlyConflict, &error), qPrintable(error));
    error = QStringLiteral("旧错误");
    result = skipStore.importSharePackage(pkg, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY(result.ok);
    QCOMPARE(result.imported, 1);
    QCOMPARE(result.skipped, 1);
    QCOMPARE(result.renamed, 0);
    QCOMPARE(result.overwritten, 0);
    QCOMPARE(result.warnings.size(), 1);
    QCOMPARE(skipStore.all().size(), 2);
    QCOMPARE(skipStore.find(QStringLiteral("local-report"))->content, QStringLiteral("旧周报"));
    QVERIFY(hasTemplateNamed(skipStore, QStringLiteral("独有")));

    // 未知策略拒绝，存储保持不变
    error = QStringLiteral("旧错误");
    result = skipStore.importSharePackage(
        pkg, static_cast<TemplateImportConflictPolicy>(99), &error);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("策略")));
    QVERIFY(!error.isEmpty());
    QCOMPARE(skipStore.all().size(), 2);

    // 非法分享包不修改存储
    error = QStringLiteral("旧错误");
    result = skipStore.importSharePackage(QByteArray("not a package"),
                                          TemplateImportConflictPolicy::Skip, &error);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(skipStore.all().size(), 2);
}

void TestTemplates::sharePackageValidationAndLimits()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    TemplateSharePackage pkg;
    QString error = QStringLiteral("旧错误");

    // 基础非法输入
    QVERIFY(!TemplateStore::parseSharePackage(QByteArray(), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("为空")));
    QVERIFY(!TemplateStore::parseSharePackage(QByteArray("not json"), &pkg, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!TemplateStore::parseSharePackage(QByteArray("[1,2]"), &pkg, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!TemplateStore::parseSharePackage(
        QByteArray(TemplateStore::kMaxSharePackageBytes + 1, ' '), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("上限")));

    // 合法最小包：缺少 exportedAt/category/description/variables 时可解析并补默认值
    QJsonArray minimalTemplates;
    QJsonObject minimalTemplate;
    minimalTemplate.insert(QStringLiteral("name"), QStringLiteral("最小模板"));
    minimalTemplate.insert(QStringLiteral("content"), QStringLiteral("你好 {{date}} {{x}}"));
    minimalTemplates.append(minimalTemplate);
    QJsonObject minimalRoot;
    minimalRoot.insert(QStringLiteral("format"), QStringLiteral("qingmo-template"));
    minimalRoot.insert(QStringLiteral("version"), 1);
    minimalRoot.insert(QStringLiteral("templates"), minimalTemplates);
    error = QStringLiteral("旧错误");
    QVERIFY2(TemplateStore::parseSharePackage(shareJsonBytes(minimalRoot), &pkg, &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(pkg.format, QStringLiteral("qingmo-template"));
    QCOMPARE(pkg.version, 1);
    QVERIFY(pkg.exportedAt.isEmpty());
    QCOMPARE(pkg.templates.size(), 1);
    QCOMPARE(pkg.templates.at(0).name, QStringLiteral("最小模板"));
    QCOMPARE(pkg.templates.at(0).category, QStringLiteral("模板"));
    QVERIFY(pkg.templates.at(0).description.isEmpty());
    QCOMPARE(pkg.templates.at(0).variables,
             QStringList({QStringLiteral("date"), QStringLiteral("x")}));

    // 输出参数为空
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(makeShareRoot(minimalTemplates)),
                                              nullptr, &error));
    QVERIFY(error.contains(QStringLiteral("输出参数")));

    // format 校验
    QJsonObject badFormat = makeShareRoot(minimalTemplates);
    badFormat.remove(QStringLiteral("format"));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badFormat), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("format")));
    badFormat = makeShareRoot(minimalTemplates);
    badFormat.insert(QStringLiteral("format"), QStringLiteral("zip"));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badFormat), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("format")));

    // version 校验
    QJsonObject badVersion = makeShareRoot(minimalTemplates);
    badVersion.insert(QStringLiteral("version"), 2);
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badVersion), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("版本")));
    badVersion.insert(QStringLiteral("version"), 1.5);
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badVersion), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("版本")));
    badVersion.insert(QStringLiteral("version"), QStringLiteral("1"));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badVersion), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("version")));
    badVersion.remove(QStringLiteral("version"));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badVersion), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("version")));

    // exportedAt 校验
    QJsonObject badExported = makeShareRoot(minimalTemplates);
    badExported.insert(QStringLiteral("exportedAt"), 123);
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badExported), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("exportedAt")));
    badExported.insert(QStringLiteral("exportedAt"), QStringLiteral("not-a-time"));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badExported), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("exportedAt")));
    badExported.insert(QStringLiteral("exportedAt"), QStringLiteral("2026-12-17T08:00:00Z"));
    QVERIFY2(TemplateStore::parseSharePackage(shareJsonBytes(badExported), &pkg, &error),
             qPrintable(error));
    QCOMPARE(pkg.exportedAt, QStringLiteral("2026-12-17T08:00:00Z"));

    // templates 校验
    QJsonObject badTemplates = makeShareRoot(minimalTemplates);
    badTemplates.remove(QStringLiteral("templates"));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badTemplates), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("templates")));
    badTemplates = makeShareRoot(minimalTemplates);
    badTemplates.insert(QStringLiteral("templates"), QJsonObject());
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badTemplates), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("templates")));
    badTemplates.insert(QStringLiteral("templates"), QJsonArray());
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(badTemplates), &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("没有模板")));

    // 模板数量上限：200 合法，201 拒绝
    QJsonArray manyTemplates;
    for (int i = 0; i < TemplateStore::kMaxShareTemplates; ++i) {
        manyTemplates.append(makeShareTemplateJson(QStringLiteral("模板%1").arg(i),
                                                   QStringLiteral("内容%1").arg(i)));
    }
    QVERIFY2(TemplateStore::parseSharePackage(shareJsonBytes(makeShareRoot(manyTemplates)),
                                              &pkg, &error), qPrintable(error));
    QCOMPARE(pkg.templates.size(), TemplateStore::kMaxShareTemplates);
    QJsonArray tooMany = manyTemplates;
    tooMany.append(makeShareTemplateJson(QStringLiteral("超限"), QStringLiteral("内容")));
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(makeShareRoot(tooMany)),
                                              &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("上限")));

    // 单条模板字段校验
    const auto parseSingle = [&](const QJsonObject& obj, QString* errOut) {
        QJsonArray arr;
        arr.append(obj);
        TemplateSharePackage parsed;
        const bool ok = TemplateStore::parseSharePackage(shareJsonBytes(makeShareRoot(arr)),
                                                         &parsed, errOut);
        return ok ? parsed : TemplateSharePackage();
    };

    QJsonArray nonObject;
    nonObject.append(123);
    QVERIFY(!TemplateStore::parseSharePackage(shareJsonBytes(makeShareRoot(nonObject)),
                                              &pkg, &error));
    QVERIFY(error.contains(QStringLiteral("对象")));

    QJsonObject badName = makeShareTemplateJson(QString(), QStringLiteral("内容"));
    error.clear();
    QVERIFY(parseSingle(badName, &error).templates.isEmpty());
    QVERIFY(!error.isEmpty());
    badName.insert(QStringLiteral("name"), 42);
    error.clear();
    QVERIFY(parseSingle(badName, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("name")));
    badName.insert(QStringLiteral("name"), QString(TemplateStore::kMaxShareNameChars + 1, QLatin1Char('a')));
    error.clear();
    QVERIFY(parseSingle(badName, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("过长")));

    QJsonObject badContent = makeShareTemplateJson(QStringLiteral("名"), QString());
    badContent.remove(QStringLiteral("content"));
    error.clear();
    QVERIFY(parseSingle(badContent, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("content")));
    badContent.insert(QStringLiteral("content"), 42);
    error.clear();
    QVERIFY(parseSingle(badContent, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("content")));
    badContent.insert(QStringLiteral("content"),
                      QString(TemplateStore::kMaxShareContentChars + 1, QLatin1Char('x')));
    error.clear();
    QVERIFY(parseSingle(badContent, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("过长")));

    QJsonObject badCategory = makeShareTemplateJson(QStringLiteral("名"), QStringLiteral("内容"));
    badCategory.insert(QStringLiteral("category"), 7);
    error.clear();
    QVERIFY(parseSingle(badCategory, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("category")));
    badCategory.insert(QStringLiteral("category"),
                       QString(TemplateStore::kMaxShareCategoryChars + 1, QLatin1Char('c')));
    error.clear();
    QVERIFY(parseSingle(badCategory, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("过长")));

    QJsonObject badDescription = makeShareTemplateJson(QStringLiteral("名"), QStringLiteral("内容"));
    badDescription.insert(QStringLiteral("description"), 7);
    error.clear();
    QVERIFY(parseSingle(badDescription, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("description")));
    badDescription.insert(QStringLiteral("description"),
                          QString(TemplateStore::kMaxShareDescriptionChars + 1, QLatin1Char('d')));
    error.clear();
    QVERIFY(parseSingle(badDescription, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("过长")));

    QJsonObject badVariables = makeShareTemplateJson(QStringLiteral("名"), QStringLiteral("内容"));
    badVariables.insert(QStringLiteral("variables"), QStringLiteral("date"));
    error.clear();
    QVERIFY(parseSingle(badVariables, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("variables")));
    QJsonArray variablesWithNumber;
    variablesWithNumber.append(QStringLiteral("date"));
    variablesWithNumber.append(3);
    badVariables.insert(QStringLiteral("variables"), variablesWithNumber);
    error.clear();
    QVERIFY(parseSingle(badVariables, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("variables")));
    QJsonArray variablesWithEmpty;
    variablesWithEmpty.append(QString());
    badVariables.insert(QStringLiteral("variables"), variablesWithEmpty);
    error.clear();
    QVERIFY(parseSingle(badVariables, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("无效变量名")));
    QJsonArray variablesTooLong;
    variablesTooLong.append(QString(65, QLatin1Char('v')));
    badVariables.insert(QStringLiteral("variables"), variablesTooLong);
    error.clear();
    QVERIFY(parseSingle(badVariables, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("无效变量名")));
    QJsonArray tooManyVars;
    for (int i = 0; i <= TemplateStore::kMaxShareVariables; ++i) {
        tooManyVars.append(QStringLiteral("v%1").arg(i));
    }
    badVariables.insert(QStringLiteral("variables"), tooManyVars);
    error.clear();
    QVERIFY(parseSingle(badVariables, &error).templates.isEmpty());
    QVERIFY(error.contains(QStringLiteral("变量数量超过上限")));

    // 变量去重
    QJsonObject varsTemplate = makeShareTemplateJson(QStringLiteral("变量模板"),
                                                     QStringLiteral("{{date}} {{date}} {{time}}"));
    QJsonArray dupVars;
    dupVars.append(QStringLiteral("date"));
    dupVars.append(QStringLiteral("date"));
    dupVars.append(QStringLiteral("time"));
    varsTemplate.insert(QStringLiteral("variables"), dupVars);
    error.clear();
    const TemplateSharePackage varsParsed = parseSingle(varsTemplate, &error);
    QVERIFY2(!varsParsed.templates.isEmpty(), qPrintable(error));
    QCOMPARE(varsParsed.templates.at(0).variables,
             QStringList({QStringLiteral("date"), QStringLiteral("time")}));

    // 导入非法包不崩溃且不改存储
    TemplateStore store(QFileInfo(QDir(temp.path()).filePath(QStringLiteral("store.json"))).absoluteFilePath());
    error = QStringLiteral("旧错误");
    const TemplateImportResult result = store.importSharePackage(QByteArray("{ broken"),
                                                                 TemplateImportConflictPolicy::Skip,
                                                                 &error);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    QVERIFY(!error.isEmpty());
    QVERIFY(store.all().isEmpty());
}

void TestTemplates::sharePackageFileRoundTrip()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    TemplateStore src(temp.filePath(QStringLiteral("src/templates.json")));
    SnippetTemplate first = makeTemplate(QStringLiteral("周报"),
                                         QStringLiteral("模板"),
                                         QStringLiteral("# {{title}} {{date}}"));
    first.id = QStringLiteral("tpl-weekly");
    SnippetTemplate second = makeTemplate(QStringLiteral("片段"),
                                          QStringLiteral("代码片段"),
                                          QStringLiteral("auto x = 1;"));
    second.id = QStringLiteral("tpl-snippet");
    QString error;
    QVERIFY2(src.add(&first, &error), qPrintable(error));
    QVERIFY2(src.add(&second, &error), qPrintable(error));

    const QString filePath = temp.filePath(QStringLiteral("share/weekly.qingmo-template"));
    error = QStringLiteral("旧错误");
    QVERIFY2(src.exportSharePackageToFile(filePath, QStringList(), &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(filePath));
    QVERIFY(QFileInfo(filePath).size() > 0);

    // 文件解析与预览
    TemplateSharePackage package;
    error = QStringLiteral("旧错误");
    QVERIFY2(TemplateStore::parseSharePackageFile(filePath, &package, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(package.format, QStringLiteral("qingmo-template"));
    QCOMPARE(package.version, 1);
    QVERIFY(!package.exportedAt.isEmpty());
    QCOMPARE(package.templates.size(), 2);
    QSet<QString> names;
    for (const TemplateShareItem& item : package.templates) {
        names.insert(item.name);
    }
    QVERIFY(names.contains(QStringLiteral("周报")));
    QVERIFY(names.contains(QStringLiteral("片段")));

    // 从文件导入
    TemplateStore dst(temp.filePath(QStringLiteral("dst/templates.json")));
    error = QStringLiteral("旧错误");
    const TemplateImportResult result = dst.importSharePackageFromFile(
        filePath, TemplateImportConflictPolicy::Skip, &error);
    QVERIFY2(result.ok, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(result.imported, 2);
    QCOMPARE(dst.all().size(), 2);
    QVERIFY(hasTemplateNamed(dst, QStringLiteral("周报")));
    QVERIFY(hasTemplateNamed(dst, QStringLiteral("片段")));

    // 指定 id 导出到文件
    const QString singlePath = temp.filePath(QStringLiteral("share/single.qingmo-template"));
    QVERIFY2(src.exportSharePackageToFile(singlePath,
                                          QStringList() << QStringLiteral("tpl-weekly"), &error),
             qPrintable(error));
    TemplateSharePackage singlePackage;
    QVERIFY2(TemplateStore::parseSharePackageFile(singlePath, &singlePackage, &error),
             qPrintable(error));
    QCOMPARE(singlePackage.templates.size(), 1);
    QCOMPARE(singlePackage.templates.at(0).name, QStringLiteral("周报"));

    // 文件级错误
    error = QStringLiteral("旧错误");
    QVERIFY(!src.exportSharePackageToFile(QString(), QStringList(), &error));
    QVERIFY(!error.isEmpty());
    error = QStringLiteral("旧错误");
    QVERIFY(!src.exportSharePackageToFile(QDir::cleanPath(temp.path()), QStringList(), &error));
    QVERIFY(!error.isEmpty());

    error = QStringLiteral("旧错误");
    QVERIFY(!TemplateStore::parseSharePackageFile(temp.filePath(QStringLiteral("missing.qingmo-template")),
                                                  &package, &error));
    QVERIFY(error.contains(QStringLiteral("不存在")));
    TemplateImportResult missingResult = dst.importSharePackageFromFile(
        temp.filePath(QStringLiteral("missing.qingmo-template")), TemplateImportConflictPolicy::Skip,
        &error);
    QVERIFY(!missingResult.ok);
    QVERIFY(!missingResult.error.isEmpty());
    QVERIFY(!error.isEmpty());

    // 超大文件受大小上限保护
    const QString hugePath = temp.filePath(QStringLiteral("huge.qingmo-template"));
    QVERIFY(writeRawFile(hugePath, QByteArray(TemplateStore::kMaxSharePackageBytes + 1, 'x')));
    error = QStringLiteral("旧错误");
    QVERIFY(!TemplateStore::parseSharePackageFile(hugePath, &package, &error));
    QVERIFY(error.contains(QStringLiteral("上限")));
}

void TestTemplates::extractVariablesFromContent()
{
    QCOMPARE(TemplateStore::extractVariables(
                 QStringLiteral("{{date}} {{time}} {{title}} {{custom_var}} {{ 中文变量  }} "
                                "{{date}} {{date }}")),
             QStringList({QStringLiteral("date"), QStringLiteral("time"),
                          QStringLiteral("title"), QStringLiteral("custom_var"),
                          QStringLiteral("中文变量")}));
    QVERIFY(TemplateStore::extractVariables(QString()).isEmpty());
    QVERIFY(TemplateStore::extractVariables(QStringLiteral("没有变量 {单个} { {x} }")).isEmpty());
    QVERIFY(TemplateStore::extractVariables(QStringLiteral("{{}} {{ }} {{   }}")).isEmpty());
    QVERIFY(TemplateStore::extractVariables(
                QStringLiteral("{{") + QString(65, QLatin1Char('a')) + QStringLiteral("}}"))
                .isEmpty());
}

void TestTemplates::viewStoreRoundTripAndCrud()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("views/database-views.json"));
    DatabaseViewStore store(path);
    QCOMPARE(store.filePath(), path);
    QVERIFY(store.views().isEmpty());
    QVERIFY(store.defaultViewId().isEmpty());
    QVERIFY(store.defaultView() == nullptr);
    QVERIFY(store.find(QStringLiteral("view-1")) == nullptr);
    QVERIFY(store.findByName(QStringLiteral("任意")) == nullptr);

    const QString defaultPath = DatabaseViewStore::defaultFilePath();
    QVERIFY(defaultPath.isEmpty()
            || defaultPath.endsWith(QStringLiteral("/database/views.json")));

    QVERIFY(DatabaseViewStore::isValidViewId(QStringLiteral("view-1")));
    QVERIFY(DatabaseViewStore::isValidViewId(QStringLiteral("view_2")));
    QVERIFY(!DatabaseViewStore::isValidViewId(QString()));
    QVERIFY(!DatabaseViewStore::isValidViewId(QStringLiteral("bad id")));
    QVERIFY(!DatabaseViewStore::isValidViewId(QStringLiteral("视图")));
    QVERIFY(!DatabaseViewStore::isValidViewId(QStringLiteral("a.b")));

    // 新增：自动生成 id、规范化字段、首个视图自动成为默认视图
    DatabaseViewConfig view1;
    view1.name = QStringLiteral("  我的视图  ");
    view1.filterText = QStringLiteral("标签 空格 ");
    view1.tags = QStringList({QStringLiteral("Qt"), QStringLiteral("qt"),
                              QStringLiteral("  知识 "), QString(),
                              QStringLiteral("Qt")});
    view1.sortColumn = QStringLiteral(" modified ");
    view1.sortDirection = DatabaseViewSortDirection::Descending;
    view1.visibleCustomColumns = QStringList({QStringLiteral("status"),
                                              QStringLiteral(" owner "),
                                              QStringLiteral("status"), QString()});
    QString error = QStringLiteral("旧错误");
    QVERIFY2(store.add(&view1, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(view1.id.startsWith(QStringLiteral("view-")));
    QVERIFY(QRegularExpression(QStringLiteral("^[A-Za-z0-9_-]+$")).match(view1.id).hasMatch());
    QCOMPARE(view1.name, QStringLiteral("我的视图"));
    QCOMPARE(view1.filterText, QStringLiteral("标签 空格 "));
    QCOMPARE(view1.tags, QStringList({QStringLiteral("Qt"), QStringLiteral("知识")}));
    QCOMPARE(view1.sortColumn, QStringLiteral("modified"));
    QCOMPARE(static_cast<int>(view1.sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Descending));
    QCOMPARE(view1.visibleCustomColumns,
             QStringList({QStringLiteral("status"), QStringLiteral("owner")}));
    QCOMPARE(store.views().size(), 1);
    QCOMPARE(store.defaultViewId(), view1.id);
    QVERIFY(store.defaultView() != nullptr);
    QCOMPARE(store.defaultView()->id, view1.id);

    // 第二个视图（显式 id；非法排序方向归一为升序；默认视图保持不变）
    DatabaseViewConfig view2;
    view2.id = QStringLiteral("fav-view");
    view2.name = QStringLiteral("My View");
    view2.filterText = QStringLiteral("筛选文本");
    view2.sortColumn = QStringLiteral("title");
    view2.sortDirection = static_cast<DatabaseViewSortDirection>(99);
    QVERIFY2(store.add(&view2, &error), qPrintable(error));
    QCOMPARE(static_cast<int>(view2.sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Ascending));
    QCOMPARE(view2.id, QStringLiteral("fav-view"));
    QCOMPARE(store.views().size(), 2);
    QCOMPARE(store.defaultViewId(), view1.id);
    QVERIFY(store.find(QStringLiteral("fav-view")) != nullptr);
    QVERIFY(store.findByName(QStringLiteral("  my view  ")) != nullptr);
    QCOMPARE(store.findByName(QStringLiteral("my view"))->id, QStringLiteral("fav-view"));

    // 名称忽略大小写唯一、非法 id、重复 id、空名称、过长名称
    DatabaseViewConfig dupName;
    dupName.name = QStringLiteral("my view");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.add(&dupName, &error));
    QVERIFY(error.contains(QStringLiteral("已存在")));
    QCOMPARE(store.views().size(), 2);

    DatabaseViewConfig badId;
    badId.id = QStringLiteral("bad id!");
    badId.name = QStringLiteral("新视图");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.add(&badId, &error));
    QVERIFY(error.contains(QStringLiteral("不合法")));

    DatabaseViewConfig dupId;
    dupId.id = QStringLiteral("fav-view");
    dupId.name = QStringLiteral("另一个视图");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.add(&dupId, &error));
    QVERIFY(error.contains(QStringLiteral("已存在")));

    DatabaseViewConfig emptyName;
    emptyName.name = QStringLiteral("   ");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.add(&emptyName, &error));
    QVERIFY(error.contains(QStringLiteral("不能为空")));

    DatabaseViewConfig longName;
    longName.name = QString(DatabaseViewStore::kMaxNameChars + 1, QLatin1Char('n'));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.add(&longName, &error));
    QVERIFY(error.contains(QStringLiteral("过长")));
    QCOMPARE(store.views().size(), 2);

    // 更新：全字段替换 + 规范化 + 重名校验
    DatabaseViewConfig updated = view2;
    updated.name = QStringLiteral("收藏夹");
    updated.filterText = QStringLiteral("新筛选");
    updated.tags = QStringList({QStringLiteral("b"), QStringLiteral("B"), QStringLiteral("a")});
    updated.sortColumn = QStringLiteral("words");
    updated.sortDirection = DatabaseViewSortDirection::Descending;
    updated.visibleCustomColumns = QStringList({QStringLiteral("col2"), QStringLiteral("col1")});
    error = QStringLiteral("旧错误");
    QVERIFY2(store.update(updated, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const DatabaseViewConfig* found = store.find(QStringLiteral("fav-view"));
    QVERIFY(found != nullptr);
    QCOMPARE(found->name, QStringLiteral("收藏夹"));
    QCOMPARE(found->filterText, QStringLiteral("新筛选"));
    QCOMPARE(found->tags, QStringList({QStringLiteral("b"), QStringLiteral("a")}));
    QCOMPARE(found->sortColumn, QStringLiteral("words"));
    QCOMPARE(static_cast<int>(found->sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Descending));
    QCOMPARE(found->visibleCustomColumns,
             QStringList({QStringLiteral("col2"), QStringLiteral("col1")}));

    DatabaseViewConfig badUpdate = updated;
    badUpdate.name = QStringLiteral("  我的视图 ");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.update(badUpdate, &error));
    QVERIFY(error.contains(QStringLiteral("已存在")));
    QCOMPARE(store.find(QStringLiteral("fav-view"))->name, QStringLiteral("收藏夹"));

    DatabaseViewConfig missingUpdate = updated;
    missingUpdate.id = QStringLiteral("missing-view");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.update(missingUpdate, &error));
    QVERIFY(error.contains(QStringLiteral("未找到")));
    badUpdate.id = QStringLiteral("bad id!");
    error = QStringLiteral("旧错误");
    QVERIFY(!store.update(badUpdate, &error));
    QVERIFY(error.contains(QStringLiteral("不合法")));

    // 重命名
    error = QStringLiteral("旧错误");
    QVERIFY(store.rename(QStringLiteral("fav-view"), QStringLiteral("  收藏视图  "), &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(store.find(QStringLiteral("fav-view"))->name, QStringLiteral("收藏视图"));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.rename(QStringLiteral("fav-view"), QStringLiteral("我的视图"), &error));
    QVERIFY(error.contains(QStringLiteral("已存在")));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.rename(QStringLiteral("fav-view"), QStringLiteral("  "), &error));
    QVERIFY(error.contains(QStringLiteral("不能为空")));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.rename(QStringLiteral("missing-view"), QStringLiteral("新名字"), &error));
    QVERIFY(error.contains(QStringLiteral("未找到")));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.rename(QStringLiteral("bad id!"), QStringLiteral("新名字"), &error));
    QVERIFY(error.contains(QStringLiteral("不合法")));

    // 设置默认
    error = QStringLiteral("旧错误");
    QVERIFY(store.setDefault(QStringLiteral("fav-view"), &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(store.defaultViewId(), QStringLiteral("fav-view"));
    QVERIFY(store.defaultView() != nullptr);
    QCOMPARE(store.defaultView()->name, QStringLiteral("收藏视图"));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.setDefault(QStringLiteral("missing-view"), &error));
    QVERIFY(error.contains(QStringLiteral("未找到")));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.setDefault(QStringLiteral("bad id!"), &error));
    QVERIFY(error.contains(QStringLiteral("不合法")));

    // 保存 / 加载往返
    error = QStringLiteral("旧错误");
    QVERIFY2(store.save(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(path));
    const QJsonDocument doc = QJsonDocument::fromJson(readRawFile(path));
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(root.value(QStringLiteral("defaultViewId")).toString(), QStringLiteral("fav-view"));
    const QJsonArray viewsArray = root.value(QStringLiteral("views")).toArray();
    QCOMPARE(viewsArray.size(), 2);
    QCOMPARE(viewsArray.at(0).toObject().value(QStringLiteral("id")).toString(), view1.id);
    QCOMPARE(viewsArray.at(0).toObject().value(QStringLiteral("sortDirection")).toString(),
             QStringLiteral("desc"));
    QCOMPARE(viewsArray.at(0).toObject().value(QStringLiteral("tags")).toArray().size(), 2);
    QCOMPARE(viewsArray.at(1).toObject().value(QStringLiteral("id")).toString(),
             QStringLiteral("fav-view"));
    QCOMPARE(viewsArray.at(1).toObject().value(QStringLiteral("sortDirection")).toString(),
             QStringLiteral("desc"));
    QCOMPARE(viewsArray.at(1).toObject().value(QStringLiteral("visibleCustomColumns")).toArray().size(), 2);

    DatabaseViewStore loaded(path);
    error = QStringLiteral("旧错误");
    QVERIFY2(loaded.load(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(loaded.views().size(), 2);
    QCOMPARE(loaded.defaultViewId(), QStringLiteral("fav-view"));
    QCOMPARE(loaded.views().at(0).id, view1.id);
    QCOMPARE(loaded.views().at(0).name, QStringLiteral("我的视图"));
    QCOMPARE(loaded.views().at(0).filterText, QStringLiteral("标签 空格 "));
    QCOMPARE(loaded.views().at(0).tags, QStringList({QStringLiteral("Qt"), QStringLiteral("知识")}));
    QCOMPARE(loaded.views().at(0).sortColumn, QStringLiteral("modified"));
    QCOMPARE(static_cast<int>(loaded.views().at(0).sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Descending));
    QCOMPARE(loaded.views().at(0).visibleCustomColumns,
             QStringList({QStringLiteral("status"), QStringLiteral("owner")}));
    QCOMPARE(loaded.views().at(1).name, QStringLiteral("收藏视图"));
    QCOMPARE(loaded.views().at(1).sortColumn, QStringLiteral("words"));

    // 删除：非默认视图不影响默认；删除默认视图回退到首个剩余视图
    error = QStringLiteral("旧错误");
    QVERIFY(store.remove(view1.id, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(store.views().size(), 1);
    QCOMPARE(store.defaultViewId(), QStringLiteral("fav-view"));
    error = QStringLiteral("旧错误");
    QVERIFY(store.remove(QStringLiteral("fav-view"), &error));
    QVERIFY(error.isEmpty());
    QVERIFY(store.views().isEmpty());
    QVERIFY(store.defaultViewId().isEmpty());
    QVERIFY(store.defaultView() == nullptr);
    error = QStringLiteral("旧错误");
    QVERIFY(!store.remove(QStringLiteral("fav-view"), &error));
    QVERIFY(error.contains(QStringLiteral("未找到")));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.remove(QStringLiteral("bad id!"), &error));
    QVERIFY(error.contains(QStringLiteral("不合法")));

    // 删除默认视图后回退首个剩余视图
    DatabaseViewConfig fallback1;
    fallback1.id = QStringLiteral("first-view");
    fallback1.name = QStringLiteral("第一");
    QVERIFY2(store.add(&fallback1, &error), qPrintable(error));
    DatabaseViewConfig fallback2;
    fallback2.id = QStringLiteral("second-view");
    fallback2.name = QStringLiteral("第二");
    QVERIFY2(store.add(&fallback2, &error), qPrintable(error));
    QVERIFY(store.setDefault(QStringLiteral("second-view"), &error));
    QCOMPARE(store.defaultViewId(), QStringLiteral("second-view"));
    QVERIFY(store.remove(QStringLiteral("second-view"), &error));
    QCOMPARE(store.defaultViewId(), QStringLiteral("first-view"));
    QCOMPARE(store.defaultView()->name, QStringLiteral("第一"));

    // clear 后保存空视图集合，可重新加载
    store.clear();
    QVERIFY(store.views().isEmpty());
    QVERIFY(store.defaultViewId().isEmpty());
    error = QStringLiteral("旧错误");
    QVERIFY2(store.save(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    DatabaseViewStore loadedEmpty(path);
    QVERIFY2(loadedEmpty.load(&error), qPrintable(error));
    QVERIFY(loadedEmpty.views().isEmpty());
    QVERIFY(loadedEmpty.defaultViewId().isEmpty());
}

void TestTemplates::viewStoreCorruptedAndEdgeFiles()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    // 空路径
    DatabaseViewStore emptyPath{QString()};
    QString error = QStringLiteral("旧错误");
    QVERIFY(!emptyPath.save(&error));
    QVERIFY(error.contains(QStringLiteral("路径为空")));
    error = QStringLiteral("旧错误");
    QVERIFY(!emptyPath.load(&error));
    QVERIFY(error.contains(QStringLiteral("路径为空")));

    // 文件缺失
    const QString missingPath = temp.filePath(QStringLiteral("missing.json"));
    DatabaseViewStore missingStore(missingPath);
    error = QStringLiteral("旧错误");
    QVERIFY(!missingStore.load(&error));
    QVERIFY(error.contains(QStringLiteral("不存在")));
    QVERIFY(missingStore.views().isEmpty());

    // 空文件 / 非法 JSON / 根数组 / 字段缺失 / 版本不符
    const QString path = temp.filePath(QStringLiteral("corrupt/views.json"));
    DatabaseViewStore store(path);
    QVERIFY(writeRawFile(path, QByteArray()));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.load(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(store.views().isEmpty());

    QVERIFY(writeRawFile(path, QByteArray("{ not json")));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.load(&error));
    QVERIFY(!error.isEmpty());

    QVERIFY(writeRawFile(path, QByteArray("[1,2,3]")));
    QVERIFY(!store.load(&error));

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":2,\"views\":[]}").toUtf8()));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.load(&error));
    QVERIFY(error.contains(QStringLiteral("版本")));

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":\"1\",\"views\":[]}").toUtf8()));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.load(&error));
    QVERIFY(error.contains(QStringLiteral("version")));

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":1}").toUtf8()));
    error = QStringLiteral("旧错误");
    QVERIFY(!store.load(&error));
    QVERIFY(error.contains(QStringLiteral("views")));

    QVERIFY(writeRawFile(path, QStringLiteral("{\"version\":1,\"views\":{}}").toUtf8()));
    QVERIFY(!store.load(&error));

    // 部分损坏条目跳过；非法字段类型容错；defaultViewId 无效回退首个合法视图
    const QString mixed = QStringLiteral(
        "{\"version\":1,\"defaultViewId\":\"missing-id\",\"views\":["
        "123,"
        "{\"id\":\"bad id\",\"name\":\"坏标识\"},"
        "{\"id\":\"ok-bad-name\",\"name\":\"   \"},"
        "{\"id\":\"view-a\",\"name\":\"视图A\",\"filterText\":\"x\","
        "\"tags\":[\"a\",2,\"A\"],\"sortColumn\":\"title\",\"sortDirection\":\"desc\","
        "\"visibleCustomColumns\":[\"c1\",null,\"c1\"]},"
        "{\"id\":\"view-a\",\"name\":\"重复标识\"},"
        "{\"id\":\"view-b\",\"name\":\"视图a\"},"
        "{\"id\":\"view-c\",\"name\":\"视图C\"},"
        "{\"id\":\"view-d\",\"name\":\"视图D\",\"tags\":\"notarray\","
        "\"visibleCustomColumns\":\"notarray\",\"sortDirection\":\"weird\"}"
        "]}");
    QVERIFY(writeRawFile(path, mixed.toUtf8()));
    error = QStringLiteral("旧错误");
    QVERIFY2(store.load(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(store.views().size(), 3);
    QCOMPARE(store.views().at(0).id, QStringLiteral("view-a"));
    QCOMPARE(store.views().at(0).name, QStringLiteral("视图A"));
    QCOMPARE(store.views().at(0).filterText, QStringLiteral("x"));
    QCOMPARE(store.views().at(0).tags, QStringList({QStringLiteral("a")}));
    QCOMPARE(store.views().at(0).sortColumn, QStringLiteral("title"));
    QCOMPARE(static_cast<int>(store.views().at(0).sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Descending));
    QCOMPARE(store.views().at(0).visibleCustomColumns, QStringList({QStringLiteral("c1")}));
    QCOMPARE(store.views().at(1).id, QStringLiteral("view-c"));
    QVERIFY(store.views().at(1).tags.isEmpty());
    QCOMPARE(static_cast<int>(store.views().at(1).sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Ascending));
    QCOMPARE(store.views().at(2).id, QStringLiteral("view-d"));
    QVERIFY(store.views().at(2).tags.isEmpty());
    QCOMPARE(static_cast<int>(store.views().at(2).sortDirection),
             static_cast<int>(DatabaseViewSortDirection::Ascending));
    QCOMPARE(store.defaultViewId(), QStringLiteral("view-a"));
    QVERIFY(store.defaultView() != nullptr);

    // 合法 defaultViewId 保留
    const QString withDefault = QStringLiteral(
        "{\"version\":1,\"defaultViewId\":\"view-b\",\"views\":["
        "{\"id\":\"view-a\",\"name\":\"A\"},"
        "{\"id\":\"view-b\",\"name\":\"B\",\"sortDirection\":\"asc\"}"
        "]}");
    QVERIFY(writeRawFile(path, withDefault.toUtf8()));
    QVERIFY(store.load(&error));
    QCOMPARE(store.views().size(), 2);
    QCOMPARE(store.defaultViewId(), QStringLiteral("view-b"));
    QCOMPARE(store.defaultView()->name, QStringLiteral("B"));

    // 有效空视图文件
    QVERIFY(writeRawFile(path,
                         QStringLiteral("{\"version\":1,\"defaultViewId\":\"\",\"views\":[]}")
                             .toUtf8()));
    QVERIFY(store.load(&error));
    QVERIFY(store.views().isEmpty());
    QVERIFY(store.defaultViewId().isEmpty());

    // 保存失败：目标路径为目录 / 父路径被普通文件占用
    DatabaseViewStore dirStore(QDir::cleanPath(temp.path()));
    error = QStringLiteral("旧错误");
    QVERIFY(!dirStore.save(&error));
    QVERIFY(!error.isEmpty());

    const QString blocker = temp.filePath(QStringLiteral("blocker.json"));
    QVERIFY(writeRawFile(blocker, QByteArray("x")));
    DatabaseViewStore blockedStore(blocker + QStringLiteral("/sub/views.json"));
    error = QStringLiteral("旧错误");
    QVERIFY(!blockedStore.save(&error));
    QVERIFY(!error.isEmpty());

    // 超大保存内容被上限拒绝
    DatabaseViewStore oversizeStore(temp.filePath(QStringLiteral("oversize/views.json")));
    DatabaseViewConfig huge;
    huge.id = QStringLiteral("huge-view");
    huge.name = QStringLiteral("超大");
    huge.filterText = QString(DatabaseViewStore::kMaxFileBytes + 1000, QLatin1Char('x'));
    QVERIFY2(oversizeStore.add(&huge, &error), qPrintable(error));
    error = QStringLiteral("旧错误");
    QVERIFY(!oversizeStore.save(&error));
    QVERIFY(error.contains(QStringLiteral("上限")));

    // 超大文件加载被上限拒绝且不消耗内存
    const QString hugePath = temp.filePath(QStringLiteral("huge/views.json"));
    QVERIFY(writeRawFile(hugePath, QByteArray(DatabaseViewStore::kMaxFileBytes + 1, 'x')));
    DatabaseViewStore hugeStore(hugePath);
    error = QStringLiteral("旧错误");
    QVERIFY(!hugeStore.load(&error));
    QVERIFY(error.contains(QStringLiteral("上限")));
    QVERIFY(hugeStore.views().isEmpty());
}

void TestTemplates::expandTemplateCursorSelectionSemantics()
{
    // {{cursor}} 定位、移除占位符
    ExpandedTemplate expanded = TemplateStore::expandTemplate(
        QStringLiteral("标题\n{{cursor}}\n正文"));
    QCOMPARE(expanded.text, QStringLiteral("标题\n\n正文"));
    QCOMPARE(expanded.cursorOffset, 3);
    QVERIFY(expanded.hasCursorPlaceholder);
    QVERIFY(!expanded.hasSelectionPlaceholder);
    QVERIFY(!expanded.wrappedSelection);

    // 多个 cursor：仅首个决定偏移，全部移除
    expanded = TemplateStore::expandTemplate(QStringLiteral("A{{cursor}}B{{cursor}}C"));
    QCOMPARE(expanded.text, QStringLiteral("ABC"));
    QCOMPARE(expanded.cursorOffset, 1);

    // 允许花括号内空白
    expanded = TemplateStore::expandTemplate(QStringLiteral("x{{ cursor }}y"));
    QCOMPARE(expanded.text, QStringLiteral("xy"));
    QCOMPARE(expanded.cursorOffset, 1);

    // 变量展开与 cursor 偏移配合
    expanded = TemplateStore::expandTemplate(
        QStringLiteral("{{title}}-{{cursor}}-{{date}}"), QStringLiteral("Doc"));
    QVERIFY(expanded.text.startsWith(QStringLiteral("Doc--")));
    QCOMPARE(expanded.cursorOffset, 4);
    QVERIFY(expanded.text.contains(QRegularExpression(QStringLiteral("\\d{4}-\\d{2}-\\d{2}"))));
    QVERIFY(!expanded.text.contains(QStringLiteral("{{")));

    // 无占位符：cursorOffset = -1，保持旧展开行为
    expanded = TemplateStore::expandTemplate(QStringLiteral("{{title}} 内容"), QStringLiteral("T"));
    QCOMPARE(expanded.text, QStringLiteral("T 内容"));
    QCOMPARE(expanded.cursorOffset, -1);
    QVERIFY(!expanded.hasCursorPlaceholder);
    QVERIFY(!expanded.hasSelectionPlaceholder);

    // selection 占位符替换
    expanded = TemplateStore::expandTemplate(QStringLiteral("**{{selection}}**"),
                                             QString(), QStringLiteral("重要"));
    QCOMPARE(expanded.text, QStringLiteral("**重要**"));
    QCOMPARE(expanded.cursorOffset, -1);
    QVERIFY(expanded.hasSelectionPlaceholder);
    QVERIFY(expanded.wrappedSelection);

    expanded = TemplateStore::expandTemplate(QStringLiteral("**{{selection}}**"));
    QCOMPARE(expanded.text, QStringLiteral("****"));
    QVERIFY(expanded.hasSelectionPlaceholder);
    QVERIFY(!expanded.wrappedSelection);

    // selection 与 cursor 同时存在
    expanded = TemplateStore::expandTemplate(QStringLiteral("{{cursor}}\n> {{selection}}"),
                                             QString(), QStringLiteral("引用"));
    QCOMPARE(expanded.text, QStringLiteral("\n> 引用"));
    QCOMPARE(expanded.cursorOffset, 0);
    QVERIFY(expanded.hasCursorPlaceholder);
    QVERIFY(expanded.hasSelectionPlaceholder);
    QVERIFY(expanded.wrappedSelection);

    // 无 selection 占位符但有 cursor：选区插入光标处，光标位于选区末尾
    expanded = TemplateStore::expandTemplate(QStringLiteral("前{{cursor}}后"),
                                             QString(), QStringLiteral("选中"));
    QCOMPARE(expanded.text, QStringLiteral("前选中后"));
    QCOMPARE(expanded.cursorOffset, 3);
    QVERIFY(!expanded.hasSelectionPlaceholder);
    QVERIFY(expanded.wrappedSelection);

    // 两者皆无：退化为前缀包裹
    expanded = TemplateStore::expandTemplate(QStringLiteral("> "), QString(), QStringLiteral("行"));
    QCOMPARE(expanded.text, QStringLiteral("> 行"));
    QCOMPARE(expanded.cursorOffset, expanded.text.size());
    QVERIFY(expanded.wrappedSelection);

    // 选区与标题中的占位符均不二次展开
    expanded = TemplateStore::expandTemplate(QStringLiteral("{{selection}}-{{date}}"),
                                             QStringLiteral("{{date}}"),
                                             QStringLiteral("{{title}}"));
    QVERIFY(expanded.text.startsWith(QStringLiteral("{{title}}-")));
    QVERIFY(!expanded.text.contains(QStringLiteral("{{date}}")));
    expanded = TemplateStore::expandTemplate(QStringLiteral("{{title}}"),
                                             QStringLiteral("{{date}}"));
    QCOMPARE(expanded.text, QStringLiteral("{{date}}"));

    // 空内容 + 非空选区
    expanded = TemplateStore::expandTemplate(QString(), QString(), QStringLiteral("选区"));
    QCOMPARE(expanded.text, QStringLiteral("选区"));
    QCOMPARE(expanded.cursorOffset, 2);
    QVERIFY(expanded.wrappedSelection);
}

void TestTemplates::saveDocumentAsTemplateValidationAndPersistence()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("config/templates.json"));
    TemplateStore store(path);

    QString error = QStringLiteral("旧错误");
    QVERIFY2(store.saveDocumentAsTemplate(QStringLiteral("日报"),
                                          QStringLiteral("# 日报\n\n正文内容\n"),
                                          QString(),
                                          QStringLiteral("来自当前文档"),
                                          &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(store.all().size(), 1);
    // all() 按值返回临时 QVector，绑定到元素引用会在完整表达式结束后悬空（macOS 上触发 SIGSEGV），按值保存副本。
    const SnippetTemplate saved = store.all().first();
    QCOMPARE(saved.name, QStringLiteral("日报"));
    QCOMPARE(saved.category, QStringLiteral("模板"));
    QCOMPARE(saved.description, QStringLiteral("来自当前文档"));
    QCOMPARE(saved.content, QStringLiteral("# 日报\n\n正文内容\n"));
    QVERIFY(saved.updatedAtMs > 0);
    QVERIFY(QFileInfo::exists(path));

    TemplateStore reloaded(path);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.all().size(), 1);
    QCOMPARE(reloaded.all().first().content, saved.content);
    QCOMPARE(reloaded.all().first().id, saved.id);

    // 同分类同名拒绝且不修改原模板
    QVERIFY(!store.saveDocumentAsTemplate(QStringLiteral("日报"),
                                          QStringLiteral("新内容"),
                                          QStringLiteral("模板"),
                                          QString(),
                                          &error));
    QVERIFY(error.contains(QStringLiteral("已存在同名")));
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().content, saved.content);

    // 不同分类允许同名
    QVERIFY2(store.saveDocumentAsTemplate(QStringLiteral("日报"),
                                          QStringLiteral("片段内容"),
                                          QStringLiteral("代码片段"),
                                          QString(),
                                          &error),
             qPrintable(error));
    QCOMPARE(store.all().size(), 2);

    // 名称/分类首尾空白归一
    QVERIFY2(store.saveDocumentAsTemplate(QStringLiteral("  自动分类  "),
                                          QStringLiteral("内容"),
                                          QStringLiteral("   "),
                                          QString(),
                                          &error),
             qPrintable(error));
    QCOMPARE(templateNamed(store, QStringLiteral("自动分类")).category, QStringLiteral("模板"));

    // 空名称/空内容/超长校验
    error.clear();
    QVERIFY(!store.saveDocumentAsTemplate(QStringLiteral("   "), QStringLiteral("内容"),
                                          QString(), QString(), &error));
    QVERIFY(error.contains(QStringLiteral("名称不能为空")));
    error.clear();
    QVERIFY(!store.saveDocumentAsTemplate(QStringLiteral("空内容"), QStringLiteral("   \n\t"),
                                          QString(), QString(), &error));
    QVERIFY(error.contains(QStringLiteral("内容不能为空")));
    error.clear();
    QVERIFY(!store.saveDocumentAsTemplate(QString(121, QLatin1Char('a')), QStringLiteral("内容"),
                                          QString(), QString(), &error));
    QVERIFY(error.contains(QStringLiteral("过长")));
    error.clear();
    QVERIFY(!store.saveDocumentAsTemplate(QStringLiteral("超长分类"), QStringLiteral("内容"),
                                          QString(61, QLatin1Char('c')), QString(), &error));
    QVERIFY(error.contains(QStringLiteral("过长")));
    error.clear();
    QVERIFY(!store.saveDocumentAsTemplate(QStringLiteral("超长描述"), QStringLiteral("内容"),
                                          QString(), QString(501, QLatin1Char('d')), &error));
    QVERIFY(error.contains(QStringLiteral("过长")));
    error.clear();
    QVERIFY(!store.saveDocumentAsTemplate(
        QStringLiteral("超长正文"),
        QString(TemplateStore::kMaxShareContentChars + 1, QLatin1Char('x')),
        QString(), QString(), &error));
    QVERIFY(error.contains(QStringLiteral("过长")));
    QCOMPARE(store.all().size(), 3);

    // 仅内存存储（无文件路径）也能成功
    TemplateStore memoryStore{QString()};
    QVERIFY2(memoryStore.saveDocumentAsTemplate(QStringLiteral("内存模板"),
                                                QStringLiteral("内存内容"),
                                                QString(), QString(), &error),
             qPrintable(error));
    QCOMPARE(memoryStore.all().size(), 1);
    QVERIFY(!memoryStore.save());

    // 写盘失败时回滚新模板
    const QString blocker = temp.filePath(QStringLiteral("blocker.json"));
    QVERIFY(writeRawFile(blocker, QByteArray("x")));
    TemplateStore blockedStore(blocker + QStringLiteral("/sub/templates.json"));
    error.clear();
    QVERIFY(!blockedStore.saveDocumentAsTemplate(QStringLiteral("回滚模板"),
                                                 QStringLiteral("内容"),
                                                 QString(), QString(), &error));
    QVERIFY(error.contains(QStringLiteral("失败")));
    QVERIFY(blockedStore.all().isEmpty());
}

void TestTemplates::dialogCursorSelectionAndSaveDocument()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("templates.json"));
    TemplateStore store(path);
    SnippetTemplate cursorTpl = makeTemplate(QStringLiteral("光标模板"),
                                             QStringLiteral("模板"),
                                             QStringLiteral("前缀{{cursor}}后缀"));
    SnippetTemplate wrapTpl = makeTemplate(QStringLiteral("包裹模板"),
                                           QStringLiteral("模板"),
                                           QStringLiteral("**{{selection}}**"));
    SnippetTemplate prefixTpl = makeTemplate(QStringLiteral("前缀模板"),
                                             QStringLiteral("模板"),
                                             QStringLiteral("> "));
    QVERIFY(store.add(&cursorTpl));
    QVERIFY(store.add(&wrapTpl));
    QVERIFY(store.add(&prefixTpl));
    QVERIFY(store.save());

    // 1) 光标模板插入：保留旧信号并新增精确偏移信号
    {
        TemplateDialog dialog(&store);
        dialog.refresh();
        auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
        auto* hint = dialog.findChild<QLabel*>(QStringLiteral("TemplateHintLabel"));
        QVERIFY(list != nullptr);
        QVERIFY(hint != nullptr);
        QVERIFY(hint->text().contains(QStringLiteral("{{date}}")));
        QVERIFY(hint->text().contains(QStringLiteral("{{cursor}}")));
        QVERIFY(hint->text().contains(QStringLiteral("{{selection}}")));
        const int row = findRowByText(list, cursorTpl.name);
        QVERIFY(row >= 0);
        list->setCurrentRow(row);

        QSignalSpy insertSpy(&dialog, &TemplateDialog::insertRequested);
        QSignalSpy offsetSpy(&dialog, &TemplateDialog::insertTemplateRequested);
        auto* insertButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateInsertButton"));
        QVERIFY(insertButton != nullptr);
        QTest::mouseClick(insertButton, Qt::LeftButton);
        QCOMPARE(insertSpy.count(), 1);
        QCOMPARE(insertSpy.at(0).at(0).toString(), QStringLiteral("前缀后缀"));
        QCOMPARE(offsetSpy.count(), 1);
        QCOMPARE(offsetSpy.at(0).at(0).toString(), QStringLiteral("前缀后缀"));
        QCOMPARE(offsetSpy.at(0).at(1).toInt(), 2);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    // 2) 选区包裹与展开 API
    {
        TemplateDialog dialog(&store);
        dialog.refresh();
        auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
        QVERIFY(list != nullptr);
        const int row = findRowByText(list, wrapTpl.name);
        QVERIFY(row >= 0);
        list->setCurrentRow(row);

        auto* wrapButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateWrapSelectionButton"));
        QVERIFY(wrapButton != nullptr);
        QCOMPARE(wrapButton->text(), QStringLiteral("用模板包裹选区"));
        QVERIFY(!wrapButton->accessibleName().isEmpty());
        QVERIFY(dialog.editorSelection().isEmpty());

        dialog.setEditorSelection(QStringLiteral("选区文字"));
        QCOMPARE(dialog.editorSelection(), QStringLiteral("选区文字"));
        const ExpandedTemplate preview = dialog.expandCurrentTemplate(QStringLiteral("预览"));
        QCOMPARE(preview.text, QStringLiteral("**预览**"));

        QSignalSpy wrapSpy(&dialog, &TemplateDialog::wrapSelectionRequested);
        QSignalSpy insertSpy(&dialog, &TemplateDialog::insertRequested);
        QTest::mouseClick(wrapButton, Qt::LeftButton);
        QCOMPARE(wrapSpy.count(), 1);
        QCOMPARE(insertSpy.count(), 0);
        QCOMPARE(wrapSpy.at(0).at(0).toString(), QStringLiteral("**选区文字**"));
        QCOMPARE(wrapSpy.at(0).at(1).toInt(), -1);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    // 3) 无选区时包裹按钮按普通插入处理
    {
        TemplateDialog dialog(&store);
        dialog.refresh();
        auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
        const int row = findRowByText(list, wrapTpl.name);
        QVERIFY(row >= 0);
        list->setCurrentRow(row);
        QSignalSpy wrapSpy(&dialog, &TemplateDialog::wrapSelectionRequested);
        QSignalSpy insertSpy(&dialog, &TemplateDialog::insertRequested);
        auto* wrapButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateWrapSelectionButton"));
        QTest::mouseClick(wrapButton, Qt::LeftButton);
        QCOMPARE(wrapSpy.count(), 0);
        QCOMPARE(insertSpy.count(), 1);
        QCOMPARE(insertSpy.at(0).at(0).toString(), QStringLiteral("****"));
    }

    // 4) 无占位符模板包裹：前缀包裹语义
    {
        TemplateDialog dialog(&store);
        dialog.refresh();
        auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"));
        const int row = findRowByText(list, prefixTpl.name);
        QVERIFY(row >= 0);
        list->setCurrentRow(row);
        dialog.setEditorSelection(QStringLiteral("引用内容"));
        QSignalSpy wrapSpy(&dialog, &TemplateDialog::wrapSelectionRequested);
        auto* wrapButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateWrapSelectionButton"));
        QTest::mouseClick(wrapButton, Qt::LeftButton);
        QCOMPARE(wrapSpy.count(), 1);
        QCOMPARE(wrapSpy.at(0).at(0).toString(), QStringLiteral("> 引用内容"));
        QCOMPARE(wrapSpy.at(0).at(1).toInt(), 6);
    }

    // 5) 当前文档另存为模板：禁用态 -> 启用 -> 保存 -> 重名自动序号 -> 空内容报错
    {
        TemplateDialog dialog(&store);
        dialog.refresh();
        auto* saveDocButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateSaveDocumentButton"));
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("TemplateStatusLabel"));
        QVERIFY(saveDocButton != nullptr);
        QVERIFY(status != nullptr);
        QVERIFY(saveDocButton->text().contains(QStringLiteral("当前文档另存为模板")));
        QVERIFY(!saveDocButton->accessibleName().isEmpty());
        QVERIFY(!dialog.hasSourceDocument());
        QVERIFY(!saveDocButton->isEnabled());
        QVERIFY(!saveDocButton->toolTip().isEmpty());

        dialog.setSourceDocument(QStringLiteral("当前笔记"),
                                 QStringLiteral("# 当前笔记\n正文内容"));
        QVERIFY(dialog.hasSourceDocument());
        QCOMPARE(dialog.sourceTitle(), QStringLiteral("当前笔记"));
        QCOMPARE(dialog.sourceContent(), QStringLiteral("# 当前笔记\n正文内容"));
        QVERIFY(saveDocButton->isEnabled());

        const int before = store.all().size();
        QTest::mouseClick(saveDocButton, Qt::LeftButton);
        QCOMPARE(store.all().size(), before + 1);
        const SnippetTemplate saved = templateNamed(store, QStringLiteral("当前笔记"));
        QCOMPARE(saved.category, QStringLiteral("模板"));
        QCOMPARE(saved.content, QStringLiteral("# 当前笔记\n正文内容"));
        QCOMPARE(saved.description, QStringLiteral("来自当前文档"));
        QCOMPARE(status->property("tone").toString(), QStringLiteral("info"));

        // 再次点击：自动追加 (2)，不覆盖已有模板
        QTest::mouseClick(saveDocButton, Qt::LeftButton);
        QCOMPARE(store.all().size(), before + 2);
        QVERIFY(hasTemplateNamed(store, QStringLiteral("当前笔记 (2)")));
        QCOMPARE(templateNamed(store, QStringLiteral("当前笔记")).content,
                 QStringLiteral("# 当前笔记\n正文内容"));

        // 预先存在同名模板时自动跳过冲突
        SnippetTemplate conflict = makeTemplate(QStringLiteral("冲突文档"),
                                                QStringLiteral("模板"),
                                                QStringLiteral("旧内容"));
        QVERIFY(store.add(&conflict));
        QVERIFY(store.save());
        dialog.setSourceDocument(QStringLiteral("冲突文档"), QStringLiteral("新文档内容"));
        QTest::mouseClick(saveDocButton, Qt::LeftButton);
        QVERIFY(hasTemplateNamed(store, QStringLiteral("冲突文档 (2)")));
        QCOMPARE(templateNamed(store, QStringLiteral("冲突文档")).content, QStringLiteral("旧内容"));

        // 新建草稿态优先采用草稿字段
        auto* newButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateNewButton"));
        QVERIFY(newButton != nullptr);
        QTest::mouseClick(newButton, Qt::LeftButton);
        auto* nameEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateNameEdit"));
        auto* categoryEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateCategoryEdit"));
        auto* descriptionEdit = dialog.findChild<QLineEdit*>(QStringLiteral("TemplateDescriptionEdit"));
        QVERIFY(nameEdit != nullptr);
        QVERIFY(categoryEdit != nullptr);
        QVERIFY(descriptionEdit != nullptr);
        nameEdit->setText(QStringLiteral("草稿模板"));
        categoryEdit->setText(QStringLiteral("片段"));
        descriptionEdit->setText(QStringLiteral("草稿描述"));
        dialog.setSourceDocument(QStringLiteral("文档标题"), QStringLiteral("草稿正文"));
        QTest::mouseClick(saveDocButton, Qt::LeftButton);
        const SnippetTemplate draftSaved = templateNamed(store, QStringLiteral("草稿模板"));
        QCOMPARE(draftSaved.category, QStringLiteral("片段"));
        QCOMPARE(draftSaved.description, QStringLiteral("草稿描述"));
        QCOMPARE(draftSaved.content, QStringLiteral("草稿正文"));

        // 空内容报错且不新增
        const int countBeforeEmpty = store.all().size();
        dialog.setSourceDocument(QStringLiteral("空文档"), QStringLiteral("  \n\t "));
        QVERIFY(saveDocButton->isEnabled());
        QTest::mouseClick(saveDocButton, Qt::LeftButton);
        QCOMPARE(store.all().size(), countBeforeEmpty);
        QCOMPARE(status->property("tone").toString(), QStringLiteral("error"));
        QVERIFY(status->text().contains(QStringLiteral("不能为空")));

        // 直接 API：指定名称/分类/描述并自动去重
        dialog.setSourceDocument(QStringLiteral("API 文档"), QStringLiteral("API 内容"));
        QString apiError = QStringLiteral("旧错误");
        QVERIFY2(dialog.saveSourceDocumentAsTemplate(QStringLiteral("API 模板"),
                                                     QStringLiteral("代码片段"),
                                                     QStringLiteral("API 描述"),
                                                     &apiError),
                 qPrintable(apiError));
        QVERIFY(apiError.isEmpty());
        QCOMPARE(templateNamed(store, QStringLiteral("API 模板")).category,
                 QStringLiteral("代码片段"));
        QVERIFY2(dialog.saveSourceDocumentAsTemplate(QStringLiteral("API 模板"),
                                                     QStringLiteral("代码片段"),
                                                     QStringLiteral("API 描述"),
                                                     &apiError),
                 qPrintable(apiError));
        QVERIFY(hasTemplateNamed(store, QStringLiteral("API 模板 (2)")));

        // 未设置源文档时 API 失败
        dialog.setSourceDocument(QString(), QString());
        QVERIFY(!dialog.hasSourceDocument());
        QVERIFY(!saveDocButton->isEnabled());
        apiError.clear();
        QVERIFY(!dialog.saveSourceDocumentAsTemplate(QStringLiteral("X"),
                                                     QString(),
                                                     QString(),
                                                     &apiError));
        QVERIFY(!apiError.isEmpty());

        // 落盘可被重新加载
        TemplateStore reloaded(path);
        QVERIFY(reloaded.load());
        QVERIFY(hasTemplateNamed(reloaded, QStringLiteral("当前笔记")));
        QVERIFY(hasTemplateNamed(reloaded, QStringLiteral("草稿模板")));
    }
}

void TestTemplates::dialogThemesAndScreenshot()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    TemplateStore store(temp.filePath(QStringLiteral("templates.json")));
    store.ensureDefaults();
    SnippetTemplate cursorTpl = makeTemplate(QStringLiteral("带光标模板"),
                                             QStringLiteral("模板"),
                                             QStringLiteral("# {{title}}\n{{cursor}}\n正文 {{date}}"));
    QVERIFY(store.add(&cursorTpl));
    QVERIFY(store.save());

    TemplateDialog dialog(&store);
    dialog.setSourceDocument(QStringLiteral("周报"),
                             QStringLiteral("# 周报\n\n本周完成：\n- 事项一\n- 事项二"));
    dialog.setEditorSelection(QStringLiteral("选中文本"));
    dialog.refresh();
    if (auto* list = dialog.findChild<QListWidget*>(QStringLiteral("TemplateList"))) {
        const int cursorRow = findRowByText(list, QStringLiteral("带光标模板"));
        if (cursorRow >= 0) {
            list->setCurrentRow(cursorRow);
        }
    }
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCoreApplication::processEvents();

    auto* saveDocButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateSaveDocumentButton"));
    auto* wrapButton = dialog.findChild<QPushButton*>(QStringLiteral("TemplateWrapSelectionButton"));
    QVERIFY(saveDocButton != nullptr);
    QVERIFY(wrapButton != nullptr);
    QVERIFY(saveDocButton->isEnabled());
    QVERIFY(!saveDocButton->accessibleName().isEmpty());
    QVERIFY(!wrapButton->accessibleName().isEmpty());

    const QString shotDir = qEnvironmentVariable("QINGMO_KNOW_SHOTS_DIR");
    if (!shotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(shotDir));
    }

    const QString originalStyle = qApp->styleSheet();
    for (const QString& themeId : {QStringLiteral("simple"), QStringLiteral("ink")}) {
        const Theme theme = makeThemeById(themeId);
        qApp->setStyleSheet(theme.appStyleSheet());
        QCoreApplication::processEvents();
        const QPixmap shot = dialog.grab();
        QVERIFY(!shot.isNull());
        QVERIFY(shot.width() == dialog.width());
        QVERIFY(shot.height() == dialog.height());
        if (!shotDir.isEmpty()) {
            const QString path = QDir(shotDir).filePath(
                QStringLiteral("templates_%1.png").arg(themeId));
            QVERIFY2(shot.save(path), qPrintable(path));
        }
    }
    qApp->setStyleSheet(originalStyle);
    QCoreApplication::processEvents();
}

QTEST_MAIN(TestTemplates)
#include "test_templates.moc"
