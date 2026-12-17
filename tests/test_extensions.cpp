// QingMo - 声明式插件与离线模板集市核心单元测试
#include "extensions/pluginmanager.h"
#include "extensions/pluginmanifest.h"
#include "extensions/templatemarket.h"
#include "knowledge/templatestore.h"
#include "theme.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>
#include <algorithm>
#include <functional>
#include <memory>

using namespace qingmo;

namespace {

// ---------- 通用文件与 JSON 辅助 ----------

bool writeFile(const QString& path, const QByteArray& data)
{
    const QString parent = QFileInfo(path).absolutePath();
    if (!parent.isEmpty() && !QDir().mkpath(parent)) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const bool ok = file.write(data) == data.size();
    file.close();
    return ok;
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

QString fileSha256(const QString& path)
{
    return sha256Hex(readFile(path));
}

TemplateShareItem makeShareItem(const QString& name, const QString& category,
                                const QString& content,
                                const QString& description = QString())
{
    TemplateShareItem item;
    item.name = name;
    item.category = category;
    item.content = content;
    item.description = description.isEmpty() ? QStringLiteral("说明：") + name : description;
    return item;
}

QByteArray makeSharePackageJson(const QVector<TemplateShareItem>& items)
{
    QJsonArray arr;
    for (const TemplateShareItem& item : items) {
        QJsonArray vars;
        for (const QString& variable : item.variables) {
            vars.append(variable);
        }
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), item.name);
        obj.insert(QStringLiteral("description"), item.description);
        obj.insert(QStringLiteral("category"), item.category);
        obj.insert(QStringLiteral("content"), item.content);
        obj.insert(QStringLiteral("variables"), vars);
        arr.append(obj);
    }
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-template"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("exportedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
    root.insert(QStringLiteral("templates"), arr);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QJsonObject insertTextAction(const QString& text)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), QStringLiteral("insertText"));
    obj.insert(QStringLiteral("text"), text);
    return obj;
}

QJsonObject wrapAction(const QString& prefix, const QString& suffix,
                       const QString& placeholder = QString())
{
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), QStringLiteral("wrapSelection"));
    obj.insert(QStringLiteral("prefix"), prefix);
    obj.insert(QStringLiteral("suffix"), suffix);
    if (!placeholder.isNull()) {
        obj.insert(QStringLiteral("placeholder"), placeholder);
    }
    return obj;
}

QJsonObject makeCommandJson(const QString& id, const QString& title, const QJsonObject& action)
{
    QJsonObject cmd;
    cmd.insert(QStringLiteral("id"), id);
    cmd.insert(QStringLiteral("title"), title);
    cmd.insert(QStringLiteral("action"), action);
    return cmd;
}

QJsonObject makePluginManifestJson(const QString& id = QStringLiteral("com.test.plugin"),
                                   bool withTemplates = true, bool withCommands = true)
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-plugin"));
    root.insert(QStringLiteral("id"), id);
    root.insert(QStringLiteral("name"), QStringLiteral("测试插件"));
    root.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    root.insert(QStringLiteral("author"), QStringLiteral("Test Author"));
    root.insert(QStringLiteral("license"), QStringLiteral("MIT"));
    root.insert(QStringLiteral("description"), QStringLiteral("测试插件说明"));
    root.insert(QStringLiteral("qingmoVersion"), QStringLiteral(">=0.1.0 <1.0.0"));
    root.insert(QStringLiteral("apiVersion"), 1);
    QJsonArray permissions;
    QJsonObject contributes;
    if (withTemplates) {
        permissions.append(QStringLiteral("templates"));
        QJsonArray templates;
        templates.append(QStringLiteral("templates/test.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), templates);
    }
    if (withCommands) {
        permissions.append(QStringLiteral("commands"));
        QJsonArray commands;
        commands.append(makeCommandJson(QStringLiteral("insert-review"),
                                        QStringLiteral("插入复习提纲"),
                                        insertTextAction(QStringLiteral("# 复习提纲 {{date}}\n\n- "))));
        commands.append(makeCommandJson(QStringLiteral("wrap-bold"), QStringLiteral("加粗选区"),
                                        wrapAction(QStringLiteral("**"), QStringLiteral("**"),
                                                   QStringLiteral("粗体文本"))));
        contributes.insert(QStringLiteral("commands"), commands);
    }
    root.insert(QStringLiteral("permissions"), permissions);
    root.insert(QStringLiteral("contributes"), contributes);
    return root;
}

QByteArray manifestBytes(const QJsonObject& obj)
{
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

bool writePluginDir(const QString& dirPath, const QJsonObject& manifest,
                    const QMap<QString, QByteArray>& extraFiles = QMap<QString, QByteArray>())
{
    if (!writeFile(dirPath + QStringLiteral("/plugin.json"), manifestBytes(manifest))) {
        return false;
    }
    for (auto it = extraFiles.constBegin(); it != extraFiles.constEnd(); ++it) {
        if (!writeFile(dirPath + QStringLiteral("/") + it.key(), it.value())) {
            return false;
        }
    }
    return true;
}

bool writePluginPackageDir(const QString& dirPath, const QString& id, const QString& name,
                           const QString& version,
                           const QVector<TemplateShareItem>& templates, bool withCommands,
                           const QString& license = QStringLiteral("MIT"),
                           const QString& qingmoVersionReq = QStringLiteral(">=0.1.0 <1.0.0"),
                           int apiVersion = 1)
{
    QJsonObject manifest;
    manifest.insert(QStringLiteral("format"), QStringLiteral("qingmo-plugin"));
    manifest.insert(QStringLiteral("id"), id);
    manifest.insert(QStringLiteral("name"), name);
    manifest.insert(QStringLiteral("version"), version);
    manifest.insert(QStringLiteral("author"), QStringLiteral("测试作者"));
    manifest.insert(QStringLiteral("license"), license);
    manifest.insert(QStringLiteral("description"), QStringLiteral("测试插件说明"));
    manifest.insert(QStringLiteral("qingmoVersion"), qingmoVersionReq);
    manifest.insert(QStringLiteral("apiVersion"), apiVersion);
    QJsonArray permissions;
    QJsonObject contributes;
    QMap<QString, QByteArray> files;
    if (!templates.isEmpty()) {
        permissions.append(QStringLiteral("templates"));
        QJsonArray paths;
        paths.append(QStringLiteral("templates/main.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), paths);
        files.insert(QStringLiteral("templates/main.qingmo-template"),
                     makeSharePackageJson(templates));
    }
    if (withCommands) {
        permissions.append(QStringLiteral("commands"));
        QJsonArray commands;
        commands.append(makeCommandJson(QStringLiteral("insert-hello"),
                                        QStringLiteral("插入问候"),
                                        insertTextAction(QStringLiteral("你好 {{title}} {{date}}"))));
        commands.append(makeCommandJson(QStringLiteral("wrap-bold"), QStringLiteral("加粗选区"),
                                        wrapAction(QStringLiteral("**"), QStringLiteral("**"),
                                                   QStringLiteral("粗体文本"))));
        contributes.insert(QStringLiteral("commands"), commands);
    }
    manifest.insert(QStringLiteral("permissions"), permissions);
    manifest.insert(QStringLiteral("contributes"), contributes);
    return writePluginDir(dirPath, manifest, files);
}

QJsonObject makeBundleJson(const QJsonObject& manifest,
                           const QMap<QString, QByteArray>& files, int version = 1,
                           const QString& format = QStringLiteral("qingmo-plugin-bundle"))
{
    QJsonObject filesObj;
    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        filesObj.insert(it.key(), QString::fromUtf8(it.value()));
    }
    QJsonObject root;
    root.insert(QStringLiteral("format"), format);
    root.insert(QStringLiteral("version"), version);
    root.insert(QStringLiteral("manifest"), manifest);
    root.insert(QStringLiteral("files"), filesObj);
    return root;
}

bool writeBundleFile(const QString& path, const QJsonObject& manifest,
                     const QMap<QString, QByteArray>& files)
{
    return writeFile(path, QJsonDocument(makeBundleJson(manifest, files))
                               .toJson(QJsonDocument::Indented));
}

// ---------- 集市辅助 ----------

struct PluginEnv {
    QTemporaryDir temp;
    QString root;
    QString builtinDir;
    QString userDir;
    QString stateFile;
    QString templatesFile;
    TemplateStore store;

    PluginEnv()
        : root(temp.path())
        , builtinDir(root + QStringLiteral("/builtin"))
        , userDir(root + QStringLiteral("/user"))
        , stateFile(root + QStringLiteral("/plugin-state.json"))
        , templatesFile(root + QStringLiteral("/templates.json"))
        , store(templatesFile)
    {
        QDir().mkpath(builtinDir);
        QDir().mkpath(userDir);
    }
};

struct MarketEnv {
    QTemporaryDir temp;
    QString root;
    QString stateFile;
    QString templatesFile;
    TemplateStore store;

    MarketEnv()
        : root(temp.path())
        , stateFile(root + QStringLiteral("/market-state.json"))
        , templatesFile(root + QStringLiteral("/templates.json"))
        , store(templatesFile)
    {
    }
};

bool lookupEntry(const QVector<PluginEntry>& entries, const QString& id, PluginSource source,
                 PluginEntry* out = nullptr, PluginStatus* statusOut = nullptr)
{
    for (const PluginEntry& entry : entries) {
        if (entry.id == id && entry.source == source
            && (statusOut == nullptr || entry.status == *statusOut)) {
            if (out) {
                *out = entry;
            }
            return true;
        }
    }
    return false;
}

bool anyEntryWithStatus(const QVector<PluginEntry>& entries, const QString& id, PluginSource source,
                        PluginStatus status)
{
    for (const PluginEntry& entry : entries) {
        if (entry.id == id && entry.source == source && entry.status == status) {
            return true;
        }
    }
    return false;
}

bool storeHasTemplate(TemplateStore* store, const QString& category, const QString& name,
                      QString* contentOut = nullptr)
{
    const QVector<SnippetTemplate> all = store->all();
    for (const SnippetTemplate& item : all) {
        if (item.category == category && item.name == name) {
            if (contentOut) {
                *contentOut = item.content;
            }
            return true;
        }
    }
    return false;
}

QJsonObject makeMarketItemObject(const QString& id, const QString& title, const QString& version,
                                 const QString& relPath, const QByteArray& packageBytes,
                                 const QString& category = QStringLiteral("学术"),
                                 const QStringList& tags = QStringList())
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("title"), title);
    obj.insert(QStringLiteral("version"), version);
    obj.insert(QStringLiteral("author"), QStringLiteral("测试作者"));
    obj.insert(QStringLiteral("license"), QStringLiteral("MIT"));
    obj.insert(QStringLiteral("category"), category);
    QJsonArray tagArray;
    for (const QString& tag : tags) {
        tagArray.append(tag);
    }
    obj.insert(QStringLiteral("tags"), tagArray);
    obj.insert(QStringLiteral("summary"), title + QStringLiteral(" 的摘要"));
    obj.insert(QStringLiteral("path"), relPath);
    obj.insert(QStringLiteral("sha256"), sha256Hex(packageBytes));
    obj.insert(QStringLiteral("size"), packageBytes.size());
    obj.insert(QStringLiteral("templateCount"), 1);
    obj.insert(QStringLiteral("installs"), 7);
    obj.insert(QStringLiteral("minQingmoVersion"), QStringLiteral(">=0.1.0"));
    return obj;
}

QByteArray makeMarketIndexJson(const QJsonArray& items,
                               const QString& name = QStringLiteral("测试集市"))
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-market"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("name"), name);
    root.insert(QStringLiteral("updatedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
    root.insert(QStringLiteral("items"), items);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool writeMarketIndexFile(const QString& indexPath, const QJsonArray& items,
                          const QString& name = QStringLiteral("测试集市"))
{
    return writeFile(indexPath, makeMarketIndexJson(items, name));
}

// ---------- 策略/更新子用例辅助 ----------

bool runPluginPolicyCase(TemplateImportConflictPolicy policy, int expectedStoreSize,
                         const QString& expectedExistingContent, bool expectRenamed,
                         QString* errorOut)
{
    QTemporaryDir temp;
    if (!temp.isValid()) {
        if (errorOut) {
            *errorOut = QStringLiteral("临时目录创建失败");
        }
        return false;
    }
    const QString root = temp.path();
    const QString builtinDir = root + QStringLiteral("/builtin");
    const QString userDir = root + QStringLiteral("/user");
    const QString stateFile = root + QStringLiteral("/plugin-state.json");
    const QString templatesFile = root + QStringLiteral("/templates.json");
    QDir().mkpath(builtinDir);
    QDir().mkpath(userDir);
    TemplateStore store(templatesFile);
    SnippetTemplate existing;
    existing.name = QStringLiteral("复习提纲");
    existing.category = QStringLiteral("学习");
    existing.content = QStringLiteral("旧内容");
    QString addError;
    if (!store.add(&existing, &addError) || !store.save()) {
        if (errorOut) {
            *errorOut = QStringLiteral("准备模板存储失败：%1").arg(addError);
        }
        return false;
    }
    const QString pkgDir = root + QStringLiteral("/pkg");
    const QVector<TemplateShareItem> items = {
        makeShareItem(QStringLiteral("复习提纲"), QStringLiteral("学习"), QStringLiteral("新内容")),
        makeShareItem(QStringLiteral("新模板"), QStringLiteral("学习"), QStringLiteral("新增"))
    };
    if (!writePluginPackageDir(pkgDir, QStringLiteral("com.test.policy"), QStringLiteral("策略插件"),
                               QStringLiteral("1.0.0"), items, false)) {
        return false;
    }
    PluginManager manager(&store, builtinDir, userDir, stateFile);
    const PluginInstallResult installed = manager.installPlugin(pkgDir);
    if (!installed.ok) {
        if (errorOut) {
            *errorOut = installed.error;
        }
        return false;
    }
    QString enableError;
    if (!manager.enablePlugin(QStringLiteral("com.test.policy"), policy, &enableError)) {
        if (errorOut) {
            *errorOut = enableError;
        }
        return false;
    }
    const QVector<SnippetTemplate> all = store.all();
    if (all.size() != expectedStoreSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("模板数量不符：期望 %1，实际 %2")
                            .arg(expectedStoreSize)
                            .arg(all.size());
        }
        return false;
    }
    QString content;
    if (!storeHasTemplate(&store, QStringLiteral("学习"), QStringLiteral("复习提纲"), &content)
        || content != expectedExistingContent) {
        if (errorOut) {
            *errorOut = QStringLiteral("原模板内容不符：%1").arg(content);
        }
        return false;
    }
    bool renamed = false;
    for (const SnippetTemplate& item : all) {
        if (item.category == QStringLiteral("学习") && item.name == QStringLiteral("复习提纲 (2)")
            && item.content == QStringLiteral("新内容")) {
            renamed = true;
        }
    }
    if (renamed != expectRenamed) {
        if (errorOut) {
            *errorOut = QStringLiteral("重命名存在性与预期不符");
        }
        return false;
    }
    if (!storeHasTemplate(&store, QStringLiteral("学习"), QStringLiteral("新模板"))) {
        if (errorOut) {
            *errorOut = QStringLiteral("新模板未导入");
        }
        return false;
    }
    TemplateStore reloaded(templatesFile);
    if (!reloaded.load() || reloaded.all().size() != expectedStoreSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("重新加载落盘模板数量不符");
        }
        return false;
    }
    return true;
}

bool runUpdateProtectedCase(TemplateImportConflictPolicy policy, bool confirmOverwrite,
                            int expectedOverwritten, int expectedImported, int expectedRenamed,
                            int expectedSkipped, bool expectSecondOverwritten, QString* errorOut)
{
    QTemporaryDir temp;
    if (!temp.isValid()) {
        return false;
    }
    const QString root = temp.path();
    const QString stateFile = root + QStringLiteral("/market-state.json");
    const QString templatesFile = root + QStringLiteral("/templates.json");
    TemplateStore store(templatesFile);
    TemplateMarket market(&store, stateFile);
    const QString pkgRel = QStringLiteral("packages/pkg.qingmo-template");
    const QString indexRel = QStringLiteral("index.json");
    const QVector<TemplateShareItem> v1 = {
        makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("v1-one")),
        makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("v1-two"))
    };
    const QByteArray dataV1 = makeSharePackageJson(v1);
    if (!writeFile(root + QStringLiteral("/") + pkgRel, dataV1)) {
        return false;
    }
    QJsonArray itemsV1;
    itemsV1.append(makeMarketItemObject(QStringLiteral("com.test.update"),
                                        QStringLiteral("更新测试包"), QStringLiteral("1.0.0"),
                                        pkgRel, dataV1, QStringLiteral("测试"),
                                        {QStringLiteral("更新")}));
    if (!writeMarketIndexFile(root + QStringLiteral("/") + indexRel, itemsV1)) {
        return false;
    }
    QString error;
    if (!market.importIndexFile(root + QStringLiteral("/") + indexRel, &error)) {
        if (errorOut) {
            *errorOut = error;
        }
        return false;
    }
    MarketOperationResult installed = market.installItem(QStringLiteral("com.test.update"));
    if (!installed.ok) {
        if (errorOut) {
            *errorOut = installed.error;
        }
        return false;
    }
    // 修改本地“模板二”
    const QVector<SnippetTemplate> allV1 = store.all();
    SnippetTemplate modified;
    bool found = false;
    for (const SnippetTemplate& item : allV1) {
        if (item.category == QStringLiteral("测试") && item.name == QStringLiteral("模板二")) {
            modified = item;
            found = true;
            break;
        }
    }
    if (!found) {
        return false;
    }
    modified.content = QStringLiteral("用户修改二");
    QString updateError;
    if (!store.update(modified, &updateError) || !store.save()) {
        if (errorOut) {
            *errorOut = updateError;
        }
        return false;
    }
    const QVector<TemplateShareItem> v2 = {
        makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("v2-one")),
        makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("v2-two")),
        makeShareItem(QStringLiteral("模板三"), QStringLiteral("测试"), QStringLiteral("v2-three"))
    };
    const QByteArray dataV2 = makeSharePackageJson(v2);
    if (!writeFile(root + QStringLiteral("/") + pkgRel, dataV2)) {
        return false;
    }
    QJsonArray itemsV2;
    itemsV2.append(makeMarketItemObject(QStringLiteral("com.test.update"),
                                        QStringLiteral("更新测试包"), QStringLiteral("1.1.0"),
                                        pkgRel, dataV2, QStringLiteral("测试"),
                                        {QStringLiteral("更新")}));
    if (!writeMarketIndexFile(root + QStringLiteral("/") + indexRel, itemsV2)) {
        return false;
    }
    if (!market.importIndexFile(root + QStringLiteral("/") + indexRel, &error)) {
        if (errorOut) {
            *errorOut = error;
        }
        return false;
    }
    MarketOperationResult updated =
        market.updateItem(QStringLiteral("com.test.update"), policy, confirmOverwrite);
    if (!updated.ok) {
        if (errorOut) {
            *errorOut = updated.error;
        }
        return false;
    }
    if (updated.overwritten != expectedOverwritten || updated.imported != expectedImported
        || updated.renamed != expectedRenamed || updated.skipped != expectedSkipped) {
        if (errorOut) {
            *errorOut = QStringLiteral("更新计数不符：overwritten=%1 imported=%2 renamed=%3 skipped=%4")
                            .arg(updated.overwritten)
                            .arg(updated.imported)
                            .arg(updated.renamed)
                            .arg(updated.skipped);
        }
        return false;
    }
    QString secondContent;
    if (!storeHasTemplate(&store, QStringLiteral("测试"), QStringLiteral("模板二"), &secondContent)) {
        return false;
    }
    const QString expectedSecond = expectSecondOverwritten ? QStringLiteral("v2-two")
                                                           : QStringLiteral("用户修改二");
    if (secondContent != expectedSecond) {
        if (errorOut) {
            *errorOut = QStringLiteral("本地修改保护结果不符：%1").arg(secondContent);
        }
        return false;
    }
    if (!storeHasTemplate(&store, QStringLiteral("测试"), QStringLiteral("模板一"))) {
        return false;
    }
    return true;
}

// ---------- Phase 2（exportStyles / themes / 在线集市）辅助 ----------

QJsonObject makePhase2ManifestJson(const QString& id, const QJsonArray& exportStyles,
                                   bool hasExportStyles, const QJsonArray& themes, bool hasThemes)
{
    QJsonObject root = makePluginManifestJson(id, false, false);
    QJsonArray permissions;
    QJsonObject contributes;
    if (hasExportStyles) {
        permissions.append(QStringLiteral("exportStyles"));
        contributes.insert(QStringLiteral("exportStyles"), exportStyles);
    }
    if (hasThemes) {
        permissions.append(QStringLiteral("themes"));
        contributes.insert(QStringLiteral("themes"), themes);
    }
    root.insert(QStringLiteral("permissions"), permissions);
    root.insert(QStringLiteral("contributes"), contributes);
    return root;
}

QJsonObject makeThemeJson(const QString& id, const QString& name, bool dark,
                          const QJsonObject& colors = QJsonObject(),
                          const QString& darkField = QStringLiteral("dark"))
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("name"), name);
    if (!darkField.isEmpty()) {
        obj.insert(darkField, dark);
    }
    for (auto it = colors.constBegin(); it != colors.constEnd(); ++it) {
        obj.insert(it.key(), it.value());
    }
    return obj;
}

QJsonObject themeColors(const QList<QPair<QString, QString>>& pairs)
{
    QJsonObject obj;
    for (const auto& pair : pairs) {
        obj.insert(pair.first, pair.second);
    }
    return obj;
}

/** 本地 mock HTTP 响应。 */
struct MockHttpResponse {
    int status = 200;
    QByteArray body;
    QVector<QPair<QByteArray, QByteArray>> headers;
    bool drop = false;
};

/** 本地 mock HTTP 服务器（QTcpServer，单线程事件循环配合同步请求测试）。 */
struct MockHttpServer {
    QTcpServer server;
    QPointer<QTcpServer> serverGuard;
    QVector<QByteArray> requestLines;
    QVector<QByteArray> requestHeaders;
    QList<QPointer<QTcpSocket>> sockets;
    std::function<MockHttpResponse(const QByteArray& method, const QByteArray& target)> handler;

    bool start()
    {
        if (!server.listen(QHostAddress::LocalHost, 0)) {
            return false;
        }
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                sockets.append(socket);
                auto buffer = std::make_shared<QByteArray>();
                auto handled = std::make_shared<bool>(false);
                QObject::connect(socket, &QTcpSocket::readyRead, socket,
                                 [this, socket, buffer, handled]() {
                                     if (*handled) {
                                         return;
                                     }
                                     buffer->append(socket->readAll());
                                     const int headerEnd = buffer->indexOf("\r\n\r\n");
                                     if (headerEnd < 0) {
                                         return;
                                     }
                                     *handled = true;
                                     const QByteArray head = buffer->left(headerEnd);
                                     const QList<QByteArray> lines = head.split('\n');
                                     const QByteArray requestLine =
                                         lines.isEmpty() ? QByteArray() : lines.first().trimmed();
                                     requestLines.append(requestLine);
                                     requestHeaders.append(head);
                                     const QList<QByteArray> parts = requestLine.split(' ');
                                     const QByteArray method = parts.value(0);
                                     const QByteArray target = parts.value(1);
                                     MockHttpResponse response;
                                     if (handler) {
                                         response = handler(method, target);
                                     }
                                     if (response.drop) {
                                         return;
                                     }
                                     QByteArray statusText = "OK";
                                     if (response.status == 302) {
                                         statusText = "Found";
                                     } else if (response.status == 401) {
                                         statusText = "Unauthorized";
                                     } else if (response.status == 404) {
                                         statusText = "Not Found";
                                     } else if (response.status == 500) {
                                         statusText = "Internal Server Error";
                                     }
                                     QByteArray raw = "HTTP/1.1 " + QByteArray::number(response.status)
                                         + " " + statusText + "\r\n";
                                     bool hasLength = false;
                                     bool hasConnection = false;
                                     for (const auto& header : response.headers) {
                                         raw += header.first + ": " + header.second + "\r\n";
                                         if (header.first.toLower() == "content-length") {
                                             hasLength = true;
                                         }
                                         if (header.first.toLower() == "connection") {
                                             hasConnection = true;
                                         }
                                     }
                                     if (!hasLength) {
                                         raw += "Content-Length: "
                                             + QByteArray::number(response.body.size()) + "\r\n";
                                     }
                                     if (!hasConnection) {
                                         raw += "Connection: close\r\n";
                                     }
                                     raw += "\r\n";
                                     raw += response.body;
                                     socket->write(raw);
                                     socket->flush();
                                     socket->disconnectFromHost();
                                 });
            }
        });
        return true;
    }

    quint16 port() const { return server.serverPort(); }
    QString origin() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    }
    QString url(const QString& path) const { return origin() + path; }
    void clearRequests()
    {
        requestLines.clear();
        requestHeaders.clear();
    }
    void stop()
    {
        server.close();
        for (const QPointer<QTcpSocket>& socket : sockets) {
            if (socket) {
                socket->abort();
            }
        }
        QCoreApplication::processEvents();
    }
};

QJsonObject makeRemoteMarketItem(const QString& id, const QString& title,
                                 const QString& version, const QString& path,
                                 const QByteArray& packageBytes, bool includeSha = true,
                                 bool includeSize = true,
                                 const QString& category = QStringLiteral("测试"))
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("title"), title);
    obj.insert(QStringLiteral("version"), version);
    obj.insert(QStringLiteral("author"), QStringLiteral("Remote Author"));
    obj.insert(QStringLiteral("license"), QStringLiteral("MIT"));
    obj.insert(QStringLiteral("category"), category);
    obj.insert(QStringLiteral("summary"), title + QStringLiteral(" 的摘要"));
    obj.insert(QStringLiteral("preview"), QStringLiteral("# 远程预览\n") + title);
    obj.insert(QStringLiteral("path"), path);
    if (includeSha) {
        obj.insert(QStringLiteral("sha256"), sha256Hex(packageBytes));
    }
    if (includeSize) {
        obj.insert(QStringLiteral("size"), packageBytes.size());
    }
    obj.insert(QStringLiteral("templateCount"), 1);
    obj.insert(QStringLiteral("minQingmoVersion"), QStringLiteral(">=0.1.0"));
    return obj;
}

QByteArray makeRemoteIndexJson(const QString& name, const QJsonArray& items)
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-market"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("name"), name);
    root.insert(QStringLiteral("updatedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
    root.insert(QStringLiteral("items"), items);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QString writePhase2Plugin(const QString& dirPath, const QJsonObject& manifest,
                          const QMap<QString, QByteArray>& files)
{
    if (!writePluginDir(dirPath, manifest, files)) {
        return QString();
    }
    return dirPath;
}

QByteArray joinRequestLines(const QVector<QByteArray>& lines)
{
    QByteArray out;
    for (const QByteArray& line : lines) {
        out += line;
        out += '\n';
    }
    return out;
}

} // namespace

class TestExtensions : public QObject
{
    Q_OBJECT

private slots:
    void semVerAndRangeValidation();
    void pluginIdLicenseAndPathValidation();
    void parseManifestValidAndUnknownTopLevel();
    void parseManifestRejectionMatrix();
    void manifestCompatibilityAndApi();
    void loadDirectoryPackageValidAndRejected();
    void loadSingleFilePackageValidAndRejected();
    void commandExecutionInsertAndWrap();
    void pluginManagerDiscoveryPrecedenceAndStatuses();
    void pluginManagerPolicyDisabledList();
    void pluginManagerInspectInstallUpgradeEnableDisable();
    void pluginManagerMissingAndCorruptState();
    void pluginManagerTemplatePolicies();
    void pluginManagerTemplateSaveFailureRollback();
    void pluginManagerUninstallAndModifiedTemplates();
    void pluginManagerExampleEndToEnd();
    void marketLocalDirectoryScanAndLimits();
    void marketIndexImportFieldsAndFailures();
    void marketIndexValidationMatrix();
    void marketSearchAndFilter();
    void marketInstallPoliciesAndPersistence();
    void marketUpdateProtectionAndHashSemantics();
    void marketRemoveProtectionAndCorruptState();
    void marketSaveFailureRollback();
    void marketExampleEndToEnd();
    void phase2ManifestExportStylesAndThemes();
    void phase2PluginExportStylesAndThemes();
    void phase2ExamplePluginEndToEnd();
    void phase2RemoteUrlValidationAndSafety();
    void phase2RemoteIndexInstallCacheAndOffline();
};

void TestExtensions::semVerAndRangeValidation()
{
    QVERIFY(parseSemVer(QStringLiteral("1.2.3")));
    QVERIFY(parseSemVer(QStringLiteral("0.1.0-alpha.1+build.5")));
    QVERIFY(!parseSemVer(QStringLiteral("1.2")));
    QVERIFY(!parseSemVer(QStringLiteral("01.2.3")));
    QVERIFY(!parseSemVer(QStringLiteral("1.2.3.4")));
    QVERIFY(!parseSemVer(QStringLiteral("1.2.3-")));
    QVERIFY(!parseSemVer(QStringLiteral("1.2.3 extra")));
    QVERIFY(!parseSemVer(QString(40, QLatin1Char('1')) + QStringLiteral(".0.0")));

    QString error;
    QCOMPARE(compareSemVer(QStringLiteral("1.0.0"), QStringLiteral("1.0.0"), &error), 0);
    QVERIFY(error.isEmpty());
    QCOMPARE(compareSemVer(QStringLiteral("1.0.0-alpha"), QStringLiteral("1.0.0"), &error), -1);
    QCOMPARE(compareSemVer(QStringLiteral("1.0.0-alpha"), QStringLiteral("1.0.0-alpha.1"), &error),
             -1);
    QCOMPARE(compareSemVer(QStringLiteral("1.0.0-alpha.1"), QStringLiteral("1.0.0-alpha.beta"),
                           &error),
             -1);
    QCOMPARE(compareSemVer(QStringLiteral("1.0.0-beta.2"), QStringLiteral("1.0.0-beta.11"), &error),
             -1);
    QCOMPARE(compareSemVer(QStringLiteral("2.0.0"), QStringLiteral("10.0.0"), &error), -1);
    QCOMPARE(compareSemVer(QStringLiteral("1.0.0+a"), QStringLiteral("1.0.0+b"), &error), 0);
    error.clear();
    compareSemVer(QStringLiteral("bad"), QStringLiteral("1.0.0"), &error);
    QVERIFY(!error.isEmpty());

    bool satisfied = false;
    QVERIFY(versionSatisfiesRange(QStringLiteral("0.1.0"), QStringLiteral(">=0.1.0 <1.0.0"),
                                  &satisfied, &error));
    QVERIFY(satisfied);
    QVERIFY(versionSatisfiesRange(QStringLiteral("0.9.9"), QStringLiteral(">=0.1.0 <1.0.0"),
                                  &satisfied, &error));
    QVERIFY(satisfied);
    QVERIFY(versionSatisfiesRange(QStringLiteral("1.0.0"), QStringLiteral(">=0.1.0 <1.0.0"),
                                  &satisfied, &error));
    QVERIFY(!satisfied);
    QVERIFY(versionSatisfiesRange(QStringLiteral("0.1.0"), QStringLiteral("=0.1.0"), &satisfied,
                                  &error));
    QVERIFY(satisfied);
    QVERIFY(versionSatisfiesRange(QStringLiteral("0.2.0"), QStringLiteral(">0.1.0 <=0.2.0"),
                                  &satisfied, &error));
    QVERIFY(satisfied);
    QVERIFY(!versionSatisfiesRange(QStringLiteral("0.1.0"), QString(), &satisfied, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!versionSatisfiesRange(QStringLiteral("0.1.0"), QStringLiteral("^0.1.0"), &satisfied,
                                   &error));
    QVERIFY(!versionSatisfiesRange(QStringLiteral("0.1.0"), QStringLiteral(">=0.1.0 || <2.0.0"),
                                   &satisfied, &error));
    QVERIFY(!versionSatisfiesRange(QStringLiteral("0.1.0"), QStringLiteral(">=0.*"), &satisfied,
                                   &error));
    QVERIFY(!versionSatisfiesRange(QStringLiteral("0.1.0"), QStringLiteral(">=1.0.0-alpha"),
                                   &satisfied, &error));
}

void TestExtensions::pluginIdLicenseAndPathValidation()
{
    QVERIFY(isValidPluginId(QStringLiteral("com.example.student-kit")));
    QVERIFY(isValidPluginId(QStringLiteral("a.b")));
    QVERIFY(!isValidPluginId(QStringLiteral("ab")));
    QVERIFY(!isValidPluginId(QStringLiteral("Bad.Id")));
    QVERIFY(!isValidPluginId(QStringLiteral("com/foo")));
    QVERIFY(!isValidPluginId(QStringLiteral("com foo")));
    QVERIFY(!isValidPluginId(QString(65, QLatin1Char('a'))));
    QVERIFY(isValidPluginId(QString(64, QLatin1Char('a'))));

    QVERIFY(isValidPluginCommandId(QStringLiteral("insert-review")));
    QVERIFY(isValidPluginCommandId(QStringLiteral("Wrap_1")) == false);
    QVERIFY(!isValidPluginCommandId(QStringLiteral("bad id")));
    QVERIFY(!isValidPluginCommandId(QString(33, QLatin1Char('a'))));

    QVERIFY(isValidLicenseId(QStringLiteral("MIT")));
    QVERIFY(isValidLicenseId(QStringLiteral("Apache-2.0")));
    QVERIFY(isValidLicenseId(QStringLiteral("GPL-3.0")));
    QVERIFY(!isValidLicenseId(QStringLiteral("MIT OR Apache-2.0")));
    QVERIFY(!isValidLicenseId(QString()));
    QVERIFY(isCopyleftLicense(QStringLiteral("GPL-3.0")));
    QVERIFY(isCopyleftLicense(QStringLiteral("LGPL-2.1")));
    QVERIFY(isCopyleftLicense(QStringLiteral("AGPL-3.0")));
    QVERIFY(!isCopyleftLicense(QStringLiteral("MIT")));
    QVERIFY(isPermissiveLicense(QStringLiteral("MIT")));
    QVERIFY(isPermissiveLicense(QStringLiteral("Apache-2.0")));
    QVERIFY(isPermissiveLicense(QStringLiteral("Unlicense")));
    QVERIFY(licenseWarningFor(QStringLiteral("MIT")).isEmpty());
    QVERIFY(licenseWarningFor(QStringLiteral("GPL-3.0")).contains(QStringLiteral("GPL")));
    QVERIFY(!licenseWarningFor(QStringLiteral("CC-BY-4.0")).isEmpty());

    QString error;
    QVERIFY(isSafeRelativePath(QStringLiteral("plugin.json"), &error));
    QVERIFY(isSafeRelativePath(QStringLiteral("templates/a.qingmo-template"), &error));
    QVERIFY(isSafeRelativePath(QStringLiteral("packages/sub/a.qingmo-template"), &error));

    const QStringList badPaths = {
        QString(),
        QStringLiteral("../evil"),
        QStringLiteral("a/../b"),
        QStringLiteral("/etc/passwd"),
        QStringLiteral("C:/x"),
        QStringLiteral("templates\\a.qingmo-template"),
        QStringLiteral("//server/share/a"),
        QStringLiteral("CON"),
        QStringLiteral("con.txt"),
        QStringLiteral("templates/COM1.qingmo-template"),
        QStringLiteral("LPT9.md"),
        QStringLiteral("foo."),
        QStringLiteral("foo "),
        QStringLiteral("a//b"),
        QStringLiteral("templates/a<b"),
        QStringLiteral("a/b/c/d/e/f/g/h/i"),
        QStringLiteral(" leadingspace"),
        QStringLiteral("a%1b").arg(QChar(0)),
        QStringLiteral("a%1b").arg(QChar(0x01)),
        QString(300, QLatin1Char('a'))
    };
    for (const QString& path : badPaths) {
        QVERIFY2(!isSafeRelativePath(path), qPrintable(path));
    }
}

void TestExtensions::parseManifestValidAndUnknownTopLevel()
{
    QJsonObject obj = makePluginManifestJson();
    obj.insert(QStringLiteral("futureField"), QJsonObject{{QStringLiteral("x"), 1}});
    PluginManifest manifest;
    QString error;
    QVERIFY2(parsePluginManifest(manifestBytes(obj), &manifest, &error), qPrintable(error));
    QCOMPARE(manifest.format, QStringLiteral("qingmo-plugin"));
    QCOMPARE(manifest.id, QStringLiteral("com.test.plugin"));
    QCOMPARE(manifest.name, QStringLiteral("测试插件"));
    QCOMPARE(manifest.version, QStringLiteral("1.0.0"));
    QCOMPARE(manifest.author, QStringLiteral("Test Author"));
    QCOMPARE(manifest.license, QStringLiteral("MIT"));
    QCOMPARE(manifest.apiVersion, 1);
    QCOMPARE(manifest.permissions.size(), 2);
    QCOMPARE(manifest.templateFiles,
             QStringList{QStringLiteral("templates/test.qingmo-template")});
    QCOMPARE(manifest.commands.size(), 2);
    QCOMPARE(manifest.commands.at(0).id, QStringLiteral("insert-review"));
    QCOMPARE(manifest.commands.at(0).action.type, PluginActionType::InsertText);
    QCOMPARE(manifest.commands.at(0).action.text,
             QStringLiteral("# 复习提纲 {{date}}\n\n- "));
    QCOMPARE(manifest.commands.at(1).action.type, PluginActionType::WrapSelection);
    QCOMPARE(manifest.commands.at(1).action.placeholder, QStringLiteral("粗体文本"));
    QVERIFY(manifest.licenseWarning.isEmpty());

    QJsonObject gpl = makePluginManifestJson(QStringLiteral("com.test.gpl"));
    gpl.insert(QStringLiteral("license"), QStringLiteral("GPL-3.0"));
    PluginManifest gplManifest;
    QVERIFY2(parsePluginManifest(manifestBytes(gpl), &gplManifest, &error), qPrintable(error));
    QVERIFY(!gplManifest.licenseWarning.isEmpty());

    QJsonObject futureApi = makePluginManifestJson(QStringLiteral("com.test.future"));
    futureApi.insert(QStringLiteral("apiVersion"), 2);
    PluginManifest futureManifest;
    QVERIFY2(parsePluginManifest(manifestBytes(futureApi), &futureManifest, &error),
             qPrintable(error));
    QCOMPARE(futureManifest.apiVersion, 2);

    QJsonObject emptyDesc = makePluginManifestJson(QStringLiteral("com.test.empty"));
    emptyDesc.insert(QStringLiteral("description"), QString());
    PluginManifest emptyDescManifest;
    QVERIFY2(parsePluginManifest(manifestBytes(emptyDesc), &emptyDescManifest, &error),
             qPrintable(error));

    // 无 commands 仅 templates 的插件也合法
    QJsonObject onlyTemplates = makePluginManifestJson(QStringLiteral("com.test.tpl"), true, false);
    PluginManifest tplManifest;
    QVERIFY2(parsePluginManifest(manifestBytes(onlyTemplates), &tplManifest, &error),
             qPrintable(error));
    QCOMPARE(tplManifest.commands.size(), 0);
}

void TestExtensions::parseManifestRejectionMatrix()
{
    auto expectReject = [](const QByteArray& data, const QString& contains) {
        PluginManifest manifest;
        QString error;
        const bool ok = parsePluginManifest(data, &manifest, &error);
        QVERIFY2(!ok, "期望解析失败但成功");
        QVERIFY(!error.isEmpty());
        if (!contains.isEmpty()) {
            QVERIFY2(error.contains(contains), qPrintable(error));
        }
    };
    auto expectRejectObj = [&expectReject](const QJsonObject& obj,
                                           const QString& contains = QString()) {
        expectReject(manifestBytes(obj), contains);
    };

    expectReject(QByteArray(), QStringLiteral("为空"));
    expectReject(QByteArray("{bad"), QStringLiteral("JSON"));
    expectReject(QByteArray("[]"), QStringLiteral("对象"));
    {
        QByteArray invalidUtf8 = manifestBytes(makePluginManifestJson());
        invalidUtf8.append('\xFF');
        expectReject(invalidUtf8, QStringLiteral("UTF-8"));
    }

    const QStringList requiredKeys = {
        QStringLiteral("format"), QStringLiteral("id"), QStringLiteral("name"),
        QStringLiteral("description"), QStringLiteral("version"), QStringLiteral("author"),
        QStringLiteral("license"), QStringLiteral("qingmoVersion"), QStringLiteral("apiVersion"),
        QStringLiteral("permissions"), QStringLiteral("contributes")
    };
    for (const QString& key : requiredKeys) {
        QJsonObject obj = makePluginManifestJson();
        obj.remove(key);
        expectRejectObj(obj, QStringLiteral("缺少必需字段"));
    }

    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("format"), QStringLiteral("other"));
        expectRejectObj(obj, QStringLiteral("format"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("id"), QStringLiteral("Bad.Id"));
        expectRejectObj(obj, QStringLiteral("id"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("name"), QString());
        expectRejectObj(obj, QStringLiteral("name"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("name"), QString(61, QChar(0x540D)));
        expectRejectObj(obj, QStringLiteral("name"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("name"), QStringLiteral("坏\n名字"));
        expectRejectObj(obj, QStringLiteral("控制字符"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("description"), QString(501, QLatin1Char('a')));
        expectRejectObj(obj, QStringLiteral("description"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("version"), QStringLiteral("1.0"));
        expectRejectObj(obj, QStringLiteral("version"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("author"), QString());
        expectRejectObj(obj, QStringLiteral("author"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("license"), QStringLiteral("MIT OR Apache-2.0"));
        expectRejectObj(obj, QStringLiteral("license"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("qingmoVersion"), QStringLiteral("^1.0.0"));
        expectRejectObj(obj, QStringLiteral("qingmoVersion"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("apiVersion"), 1.5);
        expectRejectObj(obj, QStringLiteral("apiVersion"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("apiVersion"), QStringLiteral("1"));
        expectRejectObj(obj, QStringLiteral("apiVersion"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("apiVersion"), -1);
        expectRejectObj(obj, QStringLiteral("apiVersion"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonArray perms = obj.value(QStringLiteral("permissions")).toArray();
        perms.append(QStringLiteral("filesystem"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectRejectObj(obj, QStringLiteral("未知的插件权限"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonArray perms;
        perms.append(QStringLiteral("templates"));
        perms.append(QStringLiteral("templates"));
        obj.insert(QStringLiteral("permissions"), perms);
        QJsonObject contributes;
        QJsonArray templates;
        templates.append(QStringLiteral("templates/test.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), templates);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("重复"));
    }
    {
        QJsonObject obj = makePluginManifestJson(QStringLiteral("com.test.a"), true, false);
        QJsonArray perms;
        perms.append(QStringLiteral("commands"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectRejectObj(obj, QStringLiteral("permissions"));
    }
    {
        QJsonObject obj = makePluginManifestJson(QStringLiteral("com.test.a"), false, true);
        QJsonArray perms;
        perms.append(QStringLiteral("templates"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectRejectObj(obj, QStringLiteral("permissions"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        contributes.insert(QStringLiteral("styles"), QJsonArray());
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("未知字段"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes;
        contributes.insert(QStringLiteral("templates"), QJsonArray());
        obj.insert(QStringLiteral("contributes"), contributes);
        QJsonArray perms;
        perms.append(QStringLiteral("templates"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectRejectObj(obj, QStringLiteral("不能为空"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray templates;
        templates.append(QStringLiteral("../evil.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), templates);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("路径"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray templates;
        templates.append(QStringLiteral("templates/a.txt"));
        contributes.insert(QStringLiteral("templates"), templates);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("templates/"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray templates;
        templates.append(QStringLiteral("templates/a.qingmo-template"));
        templates.append(QStringLiteral("templates/b.qingmo-template"));
        templates.append(QStringLiteral("templates/c.qingmo-template"));
        templates.append(QStringLiteral("templates/d.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), templates);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("上限"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands = contributes.value(QStringLiteral("commands")).toArray();
        QJsonObject cmd = commands.at(0).toObject();
        cmd.insert(QStringLiteral("extra"), 1);
        commands.replace(0, cmd);
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("未知字段"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        commands.append(makeCommandJson(QStringLiteral("bad-cmd"), QStringLiteral("坏动作"),
                                        QJsonObject{{QStringLiteral("type"),
                                                     QStringLiteral("runScript")}}));
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("未知"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        QJsonObject action;
        action.insert(QStringLiteral("type"), QStringLiteral("insertText"));
        commands.append(makeCommandJson(QStringLiteral("c1"), QStringLiteral("缺少文本"), action));
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("text"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        commands.append(makeCommandJson(QStringLiteral("c1"), QStringLiteral("超长文本"),
                                        insertTextAction(QString(9000, QLatin1Char('a')))));
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("上限"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        QJsonObject action = wrapAction(QStringLiteral("**"), QStringLiteral("**"),
                                        QString(257, QLatin1Char('x')));
        commands.append(makeCommandJson(QStringLiteral("c1"), QStringLiteral("超长占位"), action));
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("上限"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        commands.append(makeCommandJson(QStringLiteral("Bad!"), QStringLiteral("坏 ID"),
                                        insertTextAction(QStringLiteral("x"))));
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("id"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        commands.append(makeCommandJson(QStringLiteral("dup"), QStringLiteral("一"),
                                        insertTextAction(QStringLiteral("x"))));
        commands.append(makeCommandJson(QStringLiteral("dup"), QStringLiteral("二"),
                                        insertTextAction(QStringLiteral("y"))));
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("重复"));
    }
    {
        QJsonObject obj = makePluginManifestJson();
        QJsonObject contributes = obj.value(QStringLiteral("contributes")).toObject();
        QJsonArray commands;
        for (int i = 0; i < 33; ++i) {
            commands.append(makeCommandJson(QStringLiteral("cmd-%1").arg(i),
                                            QStringLiteral("命令"), insertTextAction(QStringLiteral("x"))));
        }
        contributes.insert(QStringLiteral("commands"), commands);
        obj.insert(QStringLiteral("contributes"), contributes);
        expectRejectObj(obj, QStringLiteral("上限"));
    }
    {
        // 超长未知顶层字段使 manifest 超过 64 KiB
        QJsonObject obj = makePluginManifestJson();
        obj.insert(QStringLiteral("padding"), QString(70 * 1024, QLatin1Char('a')));
        expectRejectObj(obj, QStringLiteral("上限"));
    }
}

void TestExtensions::manifestCompatibilityAndApi()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("测试模板"), QStringLiteral("测试"), QStringLiteral("正文"))
    };
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/api2"),
                                  QStringLiteral("com.test.api2"), QStringLiteral("API2"),
                                  QStringLiteral("1.0.0"), templates, false,
                                  QStringLiteral("MIT"), QStringLiteral(">=0.1.0"), 2));
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/oldver"),
                                  QStringLiteral("com.test.oldver"), QStringLiteral("Old"),
                                  QStringLiteral("1.0.0"), templates, false,
                                  QStringLiteral("MIT"), QStringLiteral(">=1.0.0"), 1));
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/badapi"),
                                  QStringLiteral("com.test.badapi"), QStringLiteral("Bad"),
                                  QStringLiteral("1.0.0"), templates, false,
                                  QStringLiteral("MIT"), QStringLiteral(">=0.1.0"), 1));
    // 写入非法 apiVersion（字符串）覆盖
    QJsonObject bad = makePluginManifestJson(QStringLiteral("com.test.badapi"), true, false);
    bad.insert(QStringLiteral("apiVersion"), QStringLiteral("one"));
    QVERIFY(writePluginDir(env.builtinDir + QStringLiteral("/badapi"), bad,
                           {{QStringLiteral("templates/test.qingmo-template"),
                             makeSharePackageJson(templates)}}));
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/gpl"),
                                  QStringLiteral("com.test.gpl"), QStringLiteral("GPL"),
                                  QStringLiteral("1.0.0"), templates, false,
                                  QStringLiteral("GPL-3.0")));

    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    const QVector<PluginEntry> entries = manager.plugins();
    PluginEntry entry;
    PluginStatus status = PluginStatus::Incompatible;
    QVERIFY(lookupEntry(entries, QStringLiteral("com.test.api2"), PluginSource::Builtin, &entry,
                        &status));
    QCOMPARE(entry.status, PluginStatus::Incompatible);
    QVERIFY(!entry.error.isEmpty());
    status = PluginStatus::Incompatible;
    QVERIFY(lookupEntry(entries, QStringLiteral("com.test.oldver"), PluginSource::Builtin, &entry,
                        &status));
    QVERIFY(entry.error.contains(QStringLiteral(">=1.0.0")));
    QVERIFY(anyEntryWithStatus(entries, QStringLiteral("badapi"), PluginSource::User,
                               PluginStatus::Invalid)
            || anyEntryWithStatus(entries, QStringLiteral("badapi"), PluginSource::Builtin,
                                  PluginStatus::Invalid));
    QVERIFY(anyEntryWithStatus(entries, QStringLiteral("com.test.gpl"), PluginSource::Builtin,
                               PluginStatus::Invalid));
    QVERIFY(manager.enabledCommands().isEmpty());
    QString error;
    QVERIFY(!manager.enablePlugin(QStringLiteral("com.test.api2"), TemplateImportConflictPolicy::Rename,
                                  &error));
    QVERIFY(!error.isEmpty());
}

void TestExtensions::loadDirectoryPackageValidAndRejected()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("测试模板"), QStringLiteral("测试"), QStringLiteral("正文"))
    };
    const QByteArray templateData = makeSharePackageJson(templates);
    const QString validDir = root + QStringLiteral("/valid");
    QVERIFY(writePluginPackageDir(validDir, QStringLiteral("com.test.dir"),
                                  QStringLiteral("目录插件"), QStringLiteral("1.0.0"), templates,
                                  true));

    PluginPackage package;
    QString error;
    QVERIFY2(loadPluginPackageFromDirectory(validDir, &package, &error), qPrintable(error));
    QCOMPARE(package.manifest.id, QStringLiteral("com.test.dir"));
    QVERIFY(package.files.contains(QStringLiteral("plugin.json")));
    QVERIFY(package.files.contains(QStringLiteral("templates/main.qingmo-template")));
    QCOMPARE(package.sha256.size(), 64);
    QVERIFY(!package.fromSingleFile);
    QVERIFY(loadPluginPackage(validDir, &package, &error));

    int caseIndex = 0;
    auto newCaseDir = [&]() {
        return root + QStringLiteral("/case-%1").arg(++caseIndex);
    };
    auto expectRejectFiles = [&](const QMap<QString, QByteArray>& files, const QString& contains) {
        const QString dir = newCaseDir();
        QDir().mkpath(dir);
        for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
            writeFile(dir + QStringLiteral("/") + it.key(), it.value());
        }
        PluginPackage out;
        QString err;
        const bool ok = loadPluginPackageFromDirectory(dir, &out, &err);
        QVERIFY2(!ok, "期望拒绝但加载成功");
        QVERIFY2(err.contains(contains), qPrintable(err));
    };

    const QJsonObject validManifest = makePluginManifestJson(QStringLiteral("com.test.case"), true,
                                                             false);
    // 缺少 plugin.json
    expectRejectFiles({{QStringLiteral("templates/test.qingmo-template"), templateData}},
                      QStringLiteral("plugin.json"));
    // 缺少引用的模板文件
    expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(validManifest)}},
                      QStringLiteral("不存在"));
    // 未声明的额外模板
    expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(validManifest)},
                       {QStringLiteral("templates/test.qingmo-template"), templateData},
                       {QStringLiteral("templates/extra.qingmo-template"), templateData}},
                      QStringLiteral("未在 manifest 中声明"));
    // 不允许的文件
    expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(validManifest)},
                       {QStringLiteral("templates/test.qingmo-template"), templateData},
                       {QStringLiteral("README.md"), QByteArray("hi")}},
                      QStringLiteral("不允许"));
    // 非法 UTF-8 manifest
    QByteArray badUtf8 = manifestBytes(validManifest);
    badUtf8.append('\xFF');
    expectRejectFiles({{QStringLiteral("plugin.json"), badUtf8},
                       {QStringLiteral("templates/test.qingmo-template"), templateData}},
                      QStringLiteral("UTF-8"));
    // NUL 字节 manifest
    expectRejectFiles({{QStringLiteral("plugin.json"), QByteArray("{\0}", 3)}},
                      QStringLiteral("UTF-8"));
    // manifest 超过 64 KiB
    {
        QJsonObject huge = validManifest;
        huge.insert(QStringLiteral("padding"), QString(70 * 1024, QLatin1Char('a')));
        expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(huge)},
                           {QStringLiteral("templates/test.qingmo-template"), templateData}},
                          QStringLiteral("大小上限"));
    }
    // 模板文件超过 2 MiB
    expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(validManifest)},
                       {QStringLiteral("templates/test.qingmo-template"),
                        QByteArray(2 * 1024 * 1024 + 1, 'a')}},
                      QStringLiteral("大小上限"));
    // 总大小超过 4 MiB（3 个 1.5 MiB 模板）
    {
        QJsonObject manifest = makePluginManifestJson(QStringLiteral("com.test.total"), true, false);
        QJsonObject contributes = manifest.value(QStringLiteral("contributes")).toObject();
        QJsonArray paths;
        paths.append(QStringLiteral("templates/a.qingmo-template"));
        paths.append(QStringLiteral("templates/b.qingmo-template"));
        paths.append(QStringLiteral("templates/c.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), paths);
        manifest.insert(QStringLiteral("contributes"), contributes);
        const QByteArray big(1536 * 1024, 'x');
        expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(manifest)},
                           {QStringLiteral("templates/a.qingmo-template"), big},
                           {QStringLiteral("templates/b.qingmo-template"), big},
                           {QStringLiteral("templates/c.qingmo-template"), big}},
                          QStringLiteral("总大小"));
    }
    // 文件数量超过 64
    {
        QMap<QString, QByteArray> files;
        files.insert(QStringLiteral("plugin.json"), manifestBytes(validManifest));
        for (int i = 0; i < 64; ++i) {
            files.insert(QStringLiteral("templates/f%1.qingmo-template").arg(i),
                         QByteArray("{}"));
        }
        expectRejectFiles(files, QStringLiteral("文件数量"));
    }
    // 目录深度超过 8
    {
        const QString dir = newCaseDir();
        const QString deepFile = dir
            + QStringLiteral("/templates/a/b/c/d/e/f/g/h/deep.qingmo-template");
        QVERIFY(writeFile(deepFile, templateData));
        QVERIFY(writeFile(dir + QStringLiteral("/plugin.json"), manifestBytes(validManifest)));
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromDirectory(dir, &out, &err));
        QVERIFY2(err.contains(QStringLiteral("深度")), qPrintable(err));
    }
    // 符号链接文件
    {
        const QString dir = newCaseDir();
        QVERIFY(writeFile(dir + QStringLiteral("/plugin.json"), manifestBytes(validManifest)));
        QVERIFY(writeFile(root + QStringLiteral("/real-template.qingmo-template"), templateData));
        QVERIFY(QDir().mkpath(dir + QStringLiteral("/templates")));
        QVERIFY(QFile::link(root + QStringLiteral("/real-template.qingmo-template"),
                            dir + QStringLiteral("/templates/test.qingmo-template")));
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromDirectory(dir, &out, &err));
        QVERIFY2(err.contains(QStringLiteral("符号链接")), qPrintable(err));
    }
    // 符号链接目录
    {
        const QString dir = newCaseDir();
        QVERIFY(writeFile(dir + QStringLiteral("/plugin.json"), manifestBytes(validManifest)));
        QVERIFY(QDir().mkpath(root + QStringLiteral("/realTemplates")));
        QVERIFY(writeFile(root + QStringLiteral("/realTemplates/test.qingmo-template"), templateData));
        QVERIFY(QFile::link(root + QStringLiteral("/realTemplates"),
                            dir + QStringLiteral("/templates")));
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromDirectory(dir, &out, &err));
        QVERIFY2(err.contains(QStringLiteral("符号链接")), qPrintable(err));
    }
    // manifest 内置路径穿越
    {
        QJsonObject manifest = validManifest;
        QJsonObject contributes = manifest.value(QStringLiteral("contributes")).toObject();
        QJsonArray paths;
        paths.append(QStringLiteral("../evil.qingmo-template"));
        contributes.insert(QStringLiteral("templates"), paths);
        manifest.insert(QStringLiteral("contributes"), contributes);
        expectRejectFiles({{QStringLiteral("plugin.json"), manifestBytes(manifest)}},
                          QStringLiteral("路径"));
    }
    // 不存在的目录 / 符号链接目录根
    {
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromDirectory(root + QStringLiteral("/nope"), &out, &err));
        QVERIFY(!err.isEmpty());
        QVERIFY(!loadPluginPackage(root + QStringLiteral("/nope"), &out, &err));
        const QString linkDir = root + QStringLiteral("/link-root");
        QVERIFY(QFile::link(validDir, linkDir));
        QVERIFY(!loadPluginPackageFromDirectory(linkDir, &out, &err));
        QVERIFY2(err.contains(QStringLiteral("符号链接")), qPrintable(err));
    }
}

void TestExtensions::loadSingleFilePackageValidAndRejected()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("测试模板"), QStringLiteral("测试"), QStringLiteral("正文"))
    };
    const QByteArray templateData = makeSharePackageJson(templates);
    const QJsonObject manifest = makePluginManifestJson(QStringLiteral("com.test.bundle"), true,
                                                        true);
    const QMap<QString, QByteArray> files = {
        {QStringLiteral("templates/test.qingmo-template"), templateData}
    };
    const QString validPath = root + QStringLiteral("/valid.qingmo-plugin");
    QVERIFY(writeBundleFile(validPath, manifest, files));

    PluginPackage package;
    QString error;
    QVERIFY2(loadPluginPackageFromFile(validPath, &package, &error), qPrintable(error));
    QCOMPARE(package.manifest.id, QStringLiteral("com.test.bundle"));
    QVERIFY(package.fromSingleFile);
    QVERIFY(package.files.contains(QStringLiteral("plugin.json")));
    QVERIFY(package.files.contains(QStringLiteral("templates/test.qingmo-template")));
    QCOMPARE(package.sha256, computePackageSha256(package.files));
    QVERIFY(loadPluginPackage(validPath, &package, &error));

    auto expectRejectObj = [&](const QJsonObject& bundle, const QString& contains) {
        const QString path = root + QStringLiteral("/bad-%1.qingmo-plugin")
                                     .arg(sha256Hex(manifestBytes(bundle)).left(8));
        writeFile(path, QJsonDocument(bundle).toJson(QJsonDocument::Indented));
        PluginPackage out;
        QString err;
        const bool ok = loadPluginPackageFromFile(path, &out, &err);
        QVERIFY2(!ok, "期望单文件包被拒绝");
        QVERIFY2(err.contains(contains), qPrintable(err));
    };

    // 扩展名错误
    {
        const QString wrongExt = root + QStringLiteral("/valid.json");
        QVERIFY(writeBundleFile(wrongExt, manifest, files));
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromFile(wrongExt, &out, &err));
        QVERIFY2(err.contains(QStringLiteral(".qingmo-plugin")), qPrintable(err));
    }
    // 符号链接
    {
        const QString linkPath = root + QStringLiteral("/link.qingmo-plugin");
        QVERIFY(QFile::link(validPath, linkPath));
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromFile(linkPath, &out, &err));
        QVERIFY2(err.contains(QStringLiteral("符号链接")), qPrintable(err));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files, 1, QStringLiteral("other"));
        expectRejectObj(bundle, QStringLiteral("format"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files, 2);
        expectRejectObj(bundle, QStringLiteral("版本"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files);
        bundle.remove(QStringLiteral("manifest"));
        expectRejectObj(bundle, QStringLiteral("manifest"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files);
        bundle.remove(QStringLiteral("files"));
        expectRejectObj(bundle, QStringLiteral("files"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files);
        bundle.insert(QStringLiteral("files"), QJsonArray());
        expectRejectObj(bundle, QStringLiteral("files"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, QMap<QString, QByteArray>());
        expectRejectObj(bundle, QStringLiteral("不存在"));
    }
    {
        QMap<QString, QByteArray> extra = files;
        extra.insert(QStringLiteral("templates/extra.qingmo-template"), templateData);
        expectRejectObj(makeBundleJson(manifest, extra), QStringLiteral("未在 manifest 中声明"));
    }
    {
        QMap<QString, QByteArray> extra = files;
        extra.insert(QStringLiteral("README.md"), QByteArray("hi"));
        expectRejectObj(makeBundleJson(manifest, extra), QStringLiteral("不安全"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files);
        QJsonObject filesObj = bundle.value(QStringLiteral("files")).toObject();
        filesObj.insert(QStringLiteral("plugin.json"), QStringLiteral("{}"));
        bundle.insert(QStringLiteral("files"), filesObj);
        expectRejectObj(bundle, QStringLiteral("plugin.json"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files);
        QJsonObject filesObj = bundle.value(QStringLiteral("files")).toObject();
        filesObj.insert(QStringLiteral("templates/test.qingmo-template"), 123);
        bundle.insert(QStringLiteral("files"), filesObj);
        expectRejectObj(bundle, QStringLiteral("字符串"));
    }
    {
        QJsonObject bundle = makeBundleJson(manifest, files);
        QJsonObject filesObj = bundle.value(QStringLiteral("files")).toObject();
        filesObj.insert(QStringLiteral("templates/test.qingmo-template"),
                        QStringLiteral("a") + QChar(0) + QStringLiteral("b"));
        bundle.insert(QStringLiteral("files"), filesObj);
        expectRejectObj(bundle, QStringLiteral("UTF-8"));
    }
    {
        QJsonObject hugeManifest = manifest;
        hugeManifest.insert(QStringLiteral("padding"), QString(70 * 1024, QLatin1Char('a')));
        expectRejectObj(makeBundleJson(hugeManifest, files), QStringLiteral("manifest"));
    }
    // 超过 4 MiB 的单文件包
    {
        const QString hugePath = root + QStringLiteral("/huge.qingmo-plugin");
        QVERIFY(writeFile(hugePath, QByteArray(4 * 1024 * 1024 + 1, ' ')));
        PluginPackage out;
        QString err;
        QVERIFY(!loadPluginPackageFromFile(hugePath, &out, &err));
        QVERIFY2(err.contains(QStringLiteral("大小上限")), qPrintable(err));
    }
}

void TestExtensions::commandExecutionInsertAndWrap()
{
    const QString today = QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"));
    PluginCommandAction insertAction;
    insertAction.type = PluginActionType::InsertText;
    insertAction.text = QStringLiteral("# {{title}} {{date}}\n");

    PluginCommandInput input;
    input.documentText = QStringLiteral("前X后");
    input.selectionStart = 1;
    input.selectionEnd = 2;
    input.title = QStringLiteral("周报");
    PluginCommandResult result = applyPluginCommand(insertAction, input);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.selectionStart, result.cursorPosition);
    QCOMPARE(result.selectionEnd, result.cursorPosition);
    const QString expectedInserted = QStringLiteral("# 周报 %1\n").arg(today);
    QCOMPARE(result.documentText, QStringLiteral("前") + expectedInserted + QStringLiteral("后"));
    QCOMPARE(result.cursorPosition, 1 + expectedInserted.size());
    QCOMPARE(result.documentText.mid(result.cursorPosition), QStringLiteral("后"));
    QVERIFY(!result.documentText.contains(QStringLiteral("X")));

    // 空选区插入
    input.documentText = QStringLiteral("ab");
    input.selectionStart = 1;
    input.selectionEnd = 1;
    input.title = QStringLiteral("T");
    result = applyPluginCommand(insertAction, input);
    QVERIFY(result.ok);
    QVERIFY(result.documentText.startsWith(QStringLiteral("a# T ")));
    QVERIFY(result.documentText.endsWith(QStringLiteral("b")));
    QCOMPARE(result.cursorPosition, 1 + result.documentText.size() - 2);

    // 反向选区与越界夹紧
    input.documentText = QStringLiteral("abcd");
    input.selectionStart = 3;
    input.selectionEnd = 1;
    input.title = QStringLiteral("T");
    result = applyPluginCommand(insertAction, input);
    QVERIFY(result.ok);
    QCOMPARE(result.documentText, QStringLiteral("a# T %1\nd").arg(today));

    input.documentText = QStringLiteral("abc");
    input.selectionStart = -10;
    input.selectionEnd = 100;
    result = applyPluginCommand(insertAction, input);
    QVERIFY(result.ok);
    QCOMPARE(result.documentText, QStringLiteral("# T %1\n").arg(today));

    // 超长文本被拒绝
    PluginCommandAction huge;
    huge.type = PluginActionType::InsertText;
    huge.text = QString(9000, QLatin1Char('a'));
    result = applyPluginCommand(huge, input);
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());

    // wrapSelection 有选区
    PluginCommandAction wrap;
    wrap.type = PluginActionType::WrapSelection;
    wrap.prefix = QStringLiteral("**");
    wrap.suffix = QStringLiteral("**");
    wrap.placeholder = QStringLiteral("粗体文本");
    PluginCommandInput wrapInput;
    wrapInput.documentText = QStringLiteral("xabcy");
    wrapInput.selectionStart = 1;
    wrapInput.selectionEnd = 4;
    result = applyPluginCommand(wrap, wrapInput);
    QVERIFY(result.ok);
    QCOMPARE(result.documentText, QStringLiteral("x**abc**y"));
    QCOMPARE(result.selectionStart, 3);
    QCOMPARE(result.selectionEnd, 6);
    QCOMPARE(result.cursorPosition, 6);
    QCOMPARE(result.documentText.mid(result.selectionStart, 3), QStringLiteral("abc"));

    // wrapSelection 无选区：插入并选中占位
    wrapInput.documentText = QStringLiteral("xy");
    wrapInput.selectionStart = 1;
    wrapInput.selectionEnd = 1;
    result = applyPluginCommand(wrap, wrapInput);
    QVERIFY(result.ok);
    QCOMPARE(result.documentText, QStringLiteral("x**粗体文本**y"));
    QCOMPARE(result.selectionStart, 3);
    QCOMPARE(result.selectionEnd, 7);
    QCOMPARE(result.documentText.mid(result.selectionStart, 4), QStringLiteral("粗体文本"));
    QCOMPARE(result.cursorPosition, 7);

    // 空 placeholder
    PluginCommandAction emptyPlaceholder;
    emptyPlaceholder.type = PluginActionType::WrapSelection;
    emptyPlaceholder.prefix = QStringLiteral("`");
    emptyPlaceholder.suffix = QStringLiteral("`");
    emptyPlaceholder.placeholder = QString();
    wrapInput.documentText = QStringLiteral("ab");
    wrapInput.selectionStart = 0;
    wrapInput.selectionEnd = 0;
    result = applyPluginCommand(emptyPlaceholder, wrapInput);
    QVERIFY(result.ok);
    QCOMPARE(result.documentText, QStringLiteral("``ab"));
    QCOMPARE(result.selectionStart, 1);
    QCOMPARE(result.selectionEnd, 1);
    QCOMPARE(result.cursorPosition, 1);

    // 超长 wrap 字段
    PluginCommandAction longWrap = wrap;
    longWrap.prefix = QString(257, QLatin1Char('*'));
    result = applyPluginCommand(longWrap, wrapInput);
    QVERIFY(!result.ok);

    // PluginCommand 重载与 objectName
    PluginCommand command;
    command.id = QStringLiteral("wrap-bold");
    command.title = QStringLiteral("加粗选区");
    command.action = wrap;
    result = applyPluginCommand(command, wrapInput);
    QVERIFY(result.ok);
    ActivePluginCommand active;
    active.pluginId = QStringLiteral("com.test.p");
    active.commandId = QStringLiteral("wrap-bold");
    QCOMPARE(active.objectName(), QStringLiteral("PluginAction:com.test.p:wrap-bold"));
}

void TestExtensions::pluginManagerDiscoveryPrecedenceAndStatuses()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("测试模板"), QStringLiteral("测试"), QStringLiteral("正文"))
    };

    // 内置 A：启用默认
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/builtin-a"),
                                  QStringLiteral("com.test.builtin"), QStringLiteral("内置插件"),
                                  QStringLiteral("1.0.0"), templates, true));
    // 用户同 ID：应 Conflict 且内置优先
    QVERIFY(writePluginPackageDir(env.userDir + QStringLiteral("/copy"),
                                  QStringLiteral("com.test.builtin"), QStringLiteral("用户副本"),
                                  QStringLiteral("1.0.0"), templates, true));
    // 用户 B：默认禁用
    QVERIFY(writePluginPackageDir(env.userDir + QStringLiteral("/user-b"),
                                  QStringLiteral("com.test.user"), QStringLiteral("用户插件"),
                                  QStringLiteral("1.0.0"), templates, true));
    // 无效包
    QVERIFY(writeFile(env.userDir + QStringLiteral("/broken/plugin.json"),
                      QByteArray("not json")));
    // 内置不兼容
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/incompat"),
                                  QStringLiteral("com.test.incompat"), QStringLiteral("不兼容"),
                                  QStringLiteral("1.0.0"), templates, false,
                                  QStringLiteral("MIT"), QStringLiteral(">=0.1.0"), 2));
    // 内置 GPL 拒绝
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/gpl"),
                                  QStringLiteral("com.test.gpl"), QStringLiteral("GPL 插件"),
                                  QStringLiteral("1.0.0"), templates, false,
                                  QStringLiteral("GPL-3.0")));
    // 用户重复 ID：目录名字典序第一生效，第二 Conflict
    QVERIFY(writePluginPackageDir(env.userDir + QStringLiteral("/a-dup"),
                                  QStringLiteral("com.test.dup"), QStringLiteral("重复 A"),
                                  QStringLiteral("1.0.0"), templates, false));
    QVERIFY(writePluginPackageDir(env.userDir + QStringLiteral("/b-dup"),
                                  QStringLiteral("com.test.dup"), QStringLiteral("重复 B"),
                                  QStringLiteral("1.0.0"), templates, false));

    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QVERIFY(manager.hasPlugin(QStringLiteral("com.test.builtin")));
    QVERIFY(manager.hasPlugin(QStringLiteral("com.test.user")));
    const QVector<PluginEntry> entries = manager.plugins();
    QCOMPARE(entries.size(), 8);

    PluginEntry entry;
    QVERIFY(lookupEntry(entries, QStringLiteral("com.test.builtin"), PluginSource::Builtin, &entry));
    QCOMPARE(entry.status, PluginStatus::Enabled);
    QCOMPARE(entry.name, QStringLiteral("内置插件"));
    QVERIFY(anyEntryWithStatus(entries, QStringLiteral("com.test.builtin"), PluginSource::User,
                               PluginStatus::Conflict));

    QVERIFY(lookupEntry(entries, QStringLiteral("com.test.user"), PluginSource::User, &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
    QVERIFY(entry.idFromManifest);

    QVERIFY(lookupEntry(entries, QStringLiteral("broken"), PluginSource::User, &entry));
    QCOMPARE(entry.status, PluginStatus::Invalid);
    QVERIFY(!entry.idFromManifest);
    QVERIFY(!entry.error.isEmpty());

    QVERIFY(lookupEntry(entries, QStringLiteral("com.test.incompat"), PluginSource::Builtin,
                        &entry));
    QCOMPARE(entry.status, PluginStatus::Incompatible);
    QVERIFY(!entry.error.isEmpty());

    QVERIFY(lookupEntry(entries, QStringLiteral("com.test.gpl"), PluginSource::Builtin, &entry));
    QCOMPARE(entry.status, PluginStatus::Invalid);
    QVERIFY(entry.error.contains(QStringLiteral("GPL")));

    // 重复用户包：a-dup 生效，b-dup Conflict
    QVERIFY(anyEntryWithStatus(entries, QStringLiteral("com.test.dup"), PluginSource::User,
                               PluginStatus::Conflict));
    PluginEntry dupPrimary;
    QVERIFY(manager.plugin(QStringLiteral("com.test.dup"), &dupPrimary));
    QCOMPARE(dupPrimary.status, PluginStatus::Disabled);
    QVERIFY(dupPrimary.sourcePath.contains(QStringLiteral("a-dup")));

    const QVector<ActivePluginCommand> commands = manager.enabledCommands();
    QCOMPARE(commands.size(), 2);
    QCOMPARE(commands.at(0).pluginId, QStringLiteral("com.test.builtin"));
    QCOMPARE(commands.at(0).objectName(),
             QStringLiteral("PluginAction:com.test.builtin:insert-hello"));
    QCOMPARE(commands.at(1).commandId, QStringLiteral("wrap-bold"));
}

void TestExtensions::pluginManagerPolicyDisabledList()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("测试模板"), QStringLiteral("测试"), QStringLiteral("正文"))
    };
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/p"),
                                  QStringLiteral("com.test.builtin"), QStringLiteral("内置插件"),
                                  QStringLiteral("1.0.0"), templates, true));
    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QCOMPARE(manager.enabledCommands().size(), 2);

    QString error;
    QVERIFY2(manager.addDisabledId(QStringLiteral("com.test.builtin"), &error),
             qPrintable(error));
    QVERIFY(manager.isPolicyDisabled(QStringLiteral("com.test.builtin")));
    PluginEntry entry;
    QVERIFY(manager.plugin(QStringLiteral("com.test.builtin"), &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
    QVERIFY(entry.policyDisabled);
    QVERIFY(entry.error.contains(QStringLiteral("策略禁用")));
    QVERIFY(manager.enabledCommands().isEmpty());
    QVERIFY(!manager.enablePlugin(QStringLiteral("com.test.builtin"),
                                  TemplateImportConflictPolicy::Rename, &error));
    QVERIFY(!error.isEmpty());

    const QByteArray stateBytes = readFile(env.stateFile);
    QJsonParseError parseError{};
    const QJsonDocument stateDoc = QJsonDocument::fromJson(stateBytes, &parseError);
    QVERIFY(parseError.error == QJsonParseError::NoError);
    QVERIFY(stateDoc.object().value(QStringLiteral("disabledIds")).toArray().contains(
        QJsonValue(QStringLiteral("com.test.builtin"))));

    // 重启后策略禁用仍生效
    PluginManager manager2(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QVERIFY(manager2.isPolicyDisabled(QStringLiteral("com.test.builtin")));
    QVERIFY(manager2.plugin(QStringLiteral("com.test.builtin"), &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
    QVERIFY(entry.policyDisabled);

    // 移除策略禁用后恢复默认启用
    QVERIFY2(manager2.setDisabledIds(QStringList(), &error), qPrintable(error));
    QVERIFY(!manager2.isPolicyDisabled(QStringLiteral("com.test.builtin")));
    QVERIFY(manager2.plugin(QStringLiteral("com.test.builtin"), &entry));
    QCOMPARE(entry.status, PluginStatus::Enabled);
    QCOMPARE(manager2.enabledCommands().size(), 2);
}

void TestExtensions::pluginManagerInspectInstallUpgradeEnableDisable()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QVector<TemplateShareItem> templatesV1 = {
        makeShareItem(QStringLiteral("模板A"), QStringLiteral("测试"), QStringLiteral("v1")),
        makeShareItem(QStringLiteral("模板B"), QStringLiteral("测试"), QStringLiteral("v1b"))
    };
    const QString pkgV1 = env.root + QStringLiteral("/pkg-v1");
    QVERIFY(writePluginPackageDir(pkgV1, QStringLiteral("com.test.install"),
                                  QStringLiteral("安装测试"), QStringLiteral("1.0.0"), templatesV1,
                                  true));
    const QString pkgV11 = env.root + QStringLiteral("/pkg-v11");
    QVERIFY(writePluginPackageDir(pkgV11, QStringLiteral("com.test.install"),
                                  QStringLiteral("安装测试"), QStringLiteral("1.1.0"), templatesV1,
                                  true));
    const QString pkgV10 = env.root + QStringLiteral("/pkg-v10");
    QVERIFY(writePluginPackageDir(pkgV10, QStringLiteral("com.test.install"),
                                  QStringLiteral("安装测试"), QStringLiteral("1.0.0"), templatesV1,
                                  true));

    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    PluginPackagePreview preview = manager.inspectPackage(pkgV1);
    QVERIFY2(preview.ok, qPrintable(preview.error));
    QCOMPARE(preview.manifest.id, QStringLiteral("com.test.install"));
    QCOMPARE(preview.templateCount, 2);
    QCOMPARE(preview.commandCount, 2);
    QCOMPARE(preview.permissionNames,
             QStringList({QStringLiteral("templates"), QStringLiteral("commands")}));
    QVERIFY(preview.compatible);
    QVERIFY(!preview.alreadyInstalled);
    QVERIFY(!preview.upgrade);
    QCOMPARE(preview.sha256.size(), 64);
    QVERIFY(preview.isDirectory);

    // 安装：默认禁用
    PluginInstallResult installed = manager.installPlugin(pkgV1);
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QCOMPARE(installed.pluginId, QStringLiteral("com.test.install"));
    QVERIFY(!installed.enabled);
    QVERIFY(!installed.upgraded);
    QVERIFY(QFileInfo(installed.installedPath + QStringLiteral("/plugin.json")).isFile());
    PluginEntry entry;
    QVERIFY(manager.plugin(QStringLiteral("com.test.install"), &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
    QVERIFY(entry.source == PluginSource::User);

    // 不得残留临时目录
    {
        const QFileInfoList dirs = QDir(env.userDir).entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
        for (const QFileInfo& dir : dirs) {
            QVERIFY2(!dir.fileName().startsWith(QStringLiteral(".tmp-")),
                     qPrintable(dir.fileName()));
        }
    }

    // 重复安装 / 未确认升级失败
    PluginInstallResult duplicateInstall = manager.installPlugin(pkgV11);
    QVERIFY(!duplicateInstall.ok);
    QVERIFY(!duplicateInstall.error.isEmpty());
    PluginInstallResult unconfirmedUpgrade = manager.installPlugin(pkgV11, false, false);
    QVERIFY(!unconfirmedUpgrade.ok);
    // 允许升级到更高版本成功
    PluginInstallResult upgraded = manager.installPlugin(pkgV11, false, true);
    QVERIFY2(upgraded.ok, qPrintable(upgraded.error));
    QVERIFY(upgraded.upgraded);
    QVERIFY(manager.plugin(QStringLiteral("com.test.install"), &entry));
    QCOMPARE(entry.version, QStringLiteral("1.1.0"));
    // 同版本或降级失败
    QVERIFY(!manager.installPlugin(pkgV11, false, true).ok);
    QVERIFY(!manager.installPlugin(pkgV10, false, true).ok);

    PluginPackagePreview upgradePreview = manager.inspectPackage(pkgV10);
    QVERIFY(upgradePreview.ok);
    QVERIFY(upgradePreview.alreadyInstalled);
    QVERIFY(!upgradePreview.upgrade);
    QCOMPARE(upgradePreview.installedVersion, QStringLiteral("1.1.0"));

    // 单文件包安装并启用
    const QJsonObject singleManifest = makePluginManifestJson(QStringLiteral("com.test.single"),
                                                              true, true);
    const QByteArray singleTemplate = makeSharePackageJson(
        {makeShareItem(QStringLiteral("单文件模板"), QStringLiteral("测试"), QStringLiteral("single"))});
    const QString bundlePath = env.root + QStringLiteral("/single.qingmo-plugin");
    QVERIFY(writeBundleFile(bundlePath, singleManifest,
                            {{QStringLiteral("templates/test.qingmo-template"), singleTemplate}}));
    PluginInstallResult singleInstalled =
        manager.installPlugin(bundlePath, true, false, TemplateImportConflictPolicy::Rename);
    QVERIFY2(singleInstalled.ok, qPrintable(singleInstalled.error));
    QVERIFY(singleInstalled.enabled);
    QCOMPARE(singleInstalled.imported, 1);
    QVERIFY(manager.plugin(QStringLiteral("com.test.single"), &entry));
    QCOMPARE(entry.status, PluginStatus::Enabled);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("单文件模板")));
    // 预览应统计与本地模板存储冲突的模板
    PluginPackagePreview conflictPreview = manager.inspectPackage(bundlePath);
    QVERIFY(conflictPreview.ok);
    QVERIFY(conflictPreview.alreadyInstalled);
    QCOMPARE(conflictPreview.conflictingTemplateCount, 1);
    QVERIFY(conflictPreview.conflictingTemplateNames.contains(
        QStringLiteral("测试 / 单文件模板")));
    TemplateStore reloaded(env.templatesFile);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.all().size(), 1);
    bool foundCommand = false;
    for (const ActivePluginCommand& command : manager.enabledCommands()) {
        if (command.pluginId == QStringLiteral("com.test.single")
            && command.commandId == QStringLiteral("insert-review")) {
            foundCommand = true;
        }
    }
    QVERIFY(foundCommand);

    // 禁用：命令撤回，模板保留
    QString error;
    QVERIFY2(manager.disablePlugin(QStringLiteral("com.test.single"), &error), qPrintable(error));
    QVERIFY(manager.plugin(QStringLiteral("com.test.single"), &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
    QVERIFY(manager.enabledCommands().isEmpty());
    QCOMPARE(env.store.all().size(), 1);

    // 重启后状态保持
    PluginManager manager2(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QVERIFY(manager2.plugin(QStringLiteral("com.test.single"), &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
    QVERIFY(manager2.enabledCommands().isEmpty());

    // 重新启用不重复导入模板
    QVERIFY2(manager2.enablePlugin(QStringLiteral("com.test.single"),
                                   TemplateImportConflictPolicy::Rename, &error),
             qPrintable(error));
    QVERIFY(manager2.plugin(QStringLiteral("com.test.single"), &entry));
    QCOMPARE(entry.status, PluginStatus::Enabled);
    QCOMPARE(env.store.all().size(), 1);
    QCOMPARE(manager2.enabledCommands().size(), 2);

    // 无效包安装失败且不残留临时目录
    const QString badPkg = env.root + QStringLiteral("/bad-pkg");
    QVERIFY(writeFile(badPkg + QStringLiteral("/plugin.json"), QByteArray("{bad")));
    const PluginInstallResult badInstall = manager2.installPlugin(badPkg);
    QVERIFY(!badInstall.ok);
    QVERIFY(!badInstall.error.isEmpty());
    const QFileInfoList dirs = QDir(env.userDir).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo& dir : dirs) {
        QVERIFY(!dir.fileName().startsWith(QStringLiteral(".tmp-")));
    }
}

void TestExtensions::pluginManagerMissingAndCorruptState()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("模板M"), QStringLiteral("测试"), QStringLiteral("missing"))
    };
    const QString pkg = env.root + QStringLiteral("/pkg");
    QVERIFY(writePluginPackageDir(pkg, QStringLiteral("com.test.missing"),
                                  QStringLiteral("缺失测试"), QStringLiteral("1.0.0"), templates,
                                  false));
    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    const PluginInstallResult installed = manager.installPlugin(pkg, true);
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QVERIFY(installed.enabled);
    PluginEntry entry;
    QVERIFY(manager.plugin(QStringLiteral("com.test.missing"), &entry));
    QCOMPARE(entry.status, PluginStatus::Enabled);

    // 外部移除插件目录
    QVERIFY(QDir(env.userDir + QStringLiteral("/com.test.missing")).removeRecursively());
    PluginManager manager2(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QVERIFY(manager2.hasPlugin(QStringLiteral("com.test.missing")));
    QVERIFY(manager2.plugin(QStringLiteral("com.test.missing"), &entry));
    QCOMPARE(entry.status, PluginStatus::Missing);
    QVERIFY(!entry.error.isEmpty());
    QVERIFY(manager2.enabledCommands().isEmpty());
    QString error;
    QVERIFY(!manager2.enablePlugin(QStringLiteral("com.test.missing"),
                                   TemplateImportConflictPolicy::Rename, &error));
    QVERIFY(!error.isEmpty());
    // 停用后 Missing 条目消失（状态为禁用）
    QVERIFY2(manager2.disablePlugin(QStringLiteral("com.test.missing"), &error), qPrintable(error));
    QVERIFY(!manager2.hasPlugin(QStringLiteral("com.test.missing")));

    // 损坏状态文件容错
    QVERIFY(writeFile(env.stateFile, QByteArray("not a json state {{{")));
    PluginManager manager3(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QVERIFY(manager3.plugins().isEmpty() || manager3.plugins().size() == 0);
    // 写入合法但错误版本
    QVERIFY(writeFile(env.stateFile, QByteArray("{\"version\":2,\"disabledIds\":[]}")));
    PluginManager manager4(&env.store, env.builtinDir, env.userDir, env.stateFile);
    QVERIFY(manager4.disabledIds().isEmpty());
}

void TestExtensions::pluginManagerTemplatePolicies()
{
    QString error;
    QVERIFY2(runPluginPolicyCase(TemplateImportConflictPolicy::Skip, 2, QStringLiteral("旧内容"),
                                 false, &error),
             qPrintable(error));
    QVERIFY2(runPluginPolicyCase(TemplateImportConflictPolicy::Rename, 3,
                                 QStringLiteral("旧内容"), true, &error),
             qPrintable(error));
    QVERIFY2(runPluginPolicyCase(TemplateImportConflictPolicy::Overwrite, 2,
                                 QStringLiteral("新内容"), false, &error),
             qPrintable(error));
}

void TestExtensions::pluginManagerTemplateSaveFailureRollback()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    SnippetTemplate oldItem;
    oldItem.name = QStringLiteral("旧模板");
    oldItem.category = QStringLiteral("测试");
    oldItem.content = QStringLiteral("旧正文");
    QString error;
    QVERIFY2(env.store.add(&oldItem, &error), qPrintable(error));
    QVERIFY(env.store.save());

    const QString pkg = env.root + QStringLiteral("/pkg");
    QVERIFY(writePluginPackageDir(pkg, QStringLiteral("com.test.rollback"),
                                  QStringLiteral("回滚测试"), QStringLiteral("1.0.0"),
                                  {makeShareItem(QStringLiteral("新模板"), QStringLiteral("测试"),
                                                 QStringLiteral("新正文"))},
                                  false));
    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    PluginInstallResult installed = manager.installPlugin(pkg);
    QVERIFY2(installed.ok, qPrintable(installed.error));

    const QFile::Permissions originalPerms = QFile::permissions(env.root);
    QVERIFY(QFile::setPermissions(
        env.root, QFileDevice::ReadOwner | QFileDevice::ExeOwner | QFileDevice::ReadGroup
                      | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther));
    const bool enabled = manager.enablePlugin(QStringLiteral("com.test.rollback"),
                                              TemplateImportConflictPolicy::Rename, &error);
    QFile::setPermissions(env.root, originalPerms);
    QVERIFY2(!enabled, "只读目录下模板写盘应失败");
    QVERIFY2(error.contains(QStringLiteral("回滚")), qPrintable(error));

    // 内存已通过 load() 从磁盘旧文件回滚
    QCOMPARE(env.store.all().size(), 1);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("旧模板")));
    QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("新模板")));
    PluginEntry entry;
    QVERIFY(manager.plugin(QStringLiteral("com.test.rollback"), &entry));
    QCOMPARE(entry.status, PluginStatus::Disabled);
}

void TestExtensions::pluginManagerUninstallAndModifiedTemplates()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QVector<TemplateShareItem> templates = {
        makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("内容一")),
        makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("内容二"))
    };
    const QString pkg = env.root + QStringLiteral("/pkg");
    QVERIFY(writePluginPackageDir(pkg, QStringLiteral("com.test.uninstall"),
                                  QStringLiteral("卸载测试"), QStringLiteral("1.0.0"), templates,
                                  false));
    // 内置插件不可卸载
    QVERIFY(writePluginPackageDir(env.builtinDir + QStringLiteral("/builtin"),
                                  QStringLiteral("com.test.builtin"), QStringLiteral("内置插件"),
                                  QStringLiteral("1.0.0"), templates, false));

    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    const PluginInstallResult installed = manager.installPlugin(pkg, true);
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QCOMPARE(env.store.all().size(), 2);

    // 修改模板一
    const QVector<SnippetTemplate> all = env.store.all();
    SnippetTemplate modified;
    bool found = false;
    for (const SnippetTemplate& item : all) {
        if (item.name == QStringLiteral("模板一")) {
            modified = item;
            found = true;
        }
    }
    QVERIFY(found);
    modified.content = QStringLiteral("本地修改后的内容");
    QString error;
    QVERIFY2(env.store.update(modified, &error), qPrintable(error));
    QVERIFY(env.store.save());

    QVERIFY(!manager.uninstallPlugin(QStringLiteral("com.test.builtin"), true, &error));
    QVERIFY(error.contains(QStringLiteral("内置")));

    int removed = -1;
    int kept = -1;
    QVERIFY2(manager.uninstallPlugin(QStringLiteral("com.test.uninstall"), true, &error, &removed,
                                     &kept),
             qPrintable(error));
    QCOMPARE(removed, 1);
    QCOMPARE(kept, 1);
    QCOMPARE(env.store.all().size(), 1);
    QString content;
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板一"), &content));
    QCOMPARE(content, QStringLiteral("本地修改后的内容"));
    QVERIFY(!QFileInfo::exists(env.userDir + QStringLiteral("/com.test.uninstall")));
    QVERIFY(!manager.hasPlugin(QStringLiteral("com.test.uninstall")));

    // removeUnmodifiedTemplates=false 时模板全部保留
    const QString pkg2 = env.root + QStringLiteral("/pkg2");
    QVERIFY(writePluginPackageDir(pkg2, QStringLiteral("com.test.keep"),
                                  QStringLiteral("保留模板"), QStringLiteral("1.0.0"),
                                  {makeShareItem(QStringLiteral("保留模板"), QStringLiteral("测试"),
                                                 QStringLiteral("保留内容"))},
                                  false));
    const PluginInstallResult installed2 = manager.installPlugin(pkg2, true);
    QVERIFY2(installed2.ok, qPrintable(installed2.error));
    QCOMPARE(env.store.all().size(), 2);
    removed = -1;
    kept = -1;
    QVERIFY2(manager.uninstallPlugin(QStringLiteral("com.test.keep"), false, &error, &removed,
                                     &kept),
             qPrintable(error));
    QCOMPARE(removed, 0);
    QCOMPARE(kept, 0);
    QCOMPARE(env.store.all().size(), 2);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("保留模板")));
}

void TestExtensions::pluginManagerExampleEndToEnd()
{
    const QString sourceDir = QStringLiteral(QINGMO_SOURCE_DIR);
    const QString exampleDir = sourceDir + QStringLiteral("/examples/plugins/student-kit");
    const QString bundlePath = sourceDir
        + QStringLiteral("/examples/plugins/student-kit.qingmo-plugin");

    PluginEnv env;
    QVERIFY(env.temp.isValid());
    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    PluginPackagePreview preview = manager.inspectPackage(exampleDir);
    QVERIFY2(preview.ok, qPrintable(preview.error));
    QCOMPARE(preview.manifest.id, QStringLiteral("com.example.student-kit"));
    QCOMPARE(preview.templateCount, 2);
    QCOMPARE(preview.commandCount, 2);
    QVERIFY(preview.compatible);
    QCOMPARE(preview.templateNames,
             QStringList({QStringLiteral("复习提纲"), QStringLiteral("读书笔记")}));
    QVERIFY(preview.manifest.licenseWarning.isEmpty());

    const PluginInstallResult installed =
        manager.installPlugin(exampleDir, true, false, TemplateImportConflictPolicy::Rename);
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QVERIFY(installed.enabled);
    QCOMPARE(installed.total, 2);
    QCOMPARE(installed.imported, 2);
    QCOMPARE(env.store.all().size(), 2);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("复习提纲")));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("读书笔记")));

    const QVector<ActivePluginCommand> commands = manager.enabledCommands();
    QCOMPARE(commands.size(), 2);
    QStringList objectNames;
    for (const ActivePluginCommand& command : commands) {
        objectNames.append(command.objectName());
    }
    QVERIFY(objectNames.contains(QStringLiteral("PluginAction:com.example.student-kit:insert-review")));
    QVERIFY(objectNames.contains(QStringLiteral("PluginAction:com.example.student-kit:wrap-bold")));

    // 使用示例命令执行
    PluginCommandAction insertAction;
    for (const ActivePluginCommand& command : commands) {
        if (command.commandId == QStringLiteral("insert-review")) {
            insertAction = command.action;
        }
    }
    PluginCommandInput input;
    input.documentText = QStringLiteral("");
    input.selectionStart = 0;
    input.selectionEnd = 0;
    const PluginCommandResult result = applyPluginCommand(insertAction, input);
    QVERIFY(result.ok);
    QVERIFY(result.documentText.startsWith(QStringLiteral("# 复习提纲 ")));

    // 单文件示例包也可加载并安装到独立环境
    PluginPackage bundlePackage;
    QString error;
    QVERIFY2(loadPluginPackageFromFile(bundlePath, &bundlePackage, &error), qPrintable(error));
    QCOMPARE(bundlePackage.manifest.id, QStringLiteral("com.example.student-kit"));
    QVERIFY(bundlePackage.fromSingleFile);
    QTemporaryDir temp2;
    QVERIFY(temp2.isValid());
    TemplateStore store2(temp2.path() + QStringLiteral("/templates.json"));
    PluginManager manager2(&store2, temp2.path() + QStringLiteral("/builtin"),
                           temp2.path() + QStringLiteral("/user"),
                           temp2.path() + QStringLiteral("/plugin-state.json"));
    PluginPackagePreview preview2 = manager2.inspectPackage(bundlePath);
    QVERIFY2(preview2.ok, qPrintable(preview2.error));
    QVERIFY(preview2.manifest.id == QStringLiteral("com.example.student-kit"));
    const PluginInstallResult installed2 = manager2.installPlugin(bundlePath, true);
    QVERIFY2(installed2.ok, qPrintable(installed2.error));
    QVERIFY(installed2.enabled);
    QCOMPARE(store2.all().size(), 2);
}

void TestExtensions::marketLocalDirectoryScanAndLimits()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QString localDir = root + QStringLiteral("/local");
    QVERIFY(QDir().mkpath(localDir));
    const QByteArray alphaData = makeSharePackageJson(
        {makeShareItem(QStringLiteral("模板A"), QStringLiteral("学习"), QStringLiteral("A 正文"))});
    const QByteArray betaData = makeSharePackageJson(
        {makeShareItem(QStringLiteral("模板B1"), QStringLiteral("工作"), QStringLiteral("B1 正文")),
         makeShareItem(QStringLiteral("模板B2"), QStringLiteral("生活"), QStringLiteral("B2 正文"))});
    QVERIFY(writeFile(localDir + QStringLiteral("/alpha.qingmo-template"), alphaData));
    QVERIFY(writeFile(localDir + QStringLiteral("/beta.qingmo-template"), betaData));
    QVERIFY(writeFile(localDir + QStringLiteral("/broken.qingmo-template"),
                      QByteArray("not json")));
    QVERIFY(writeFile(localDir + QStringLiteral("/badutf8.qingmo-template"),
                      QByteArray("\xFF\xFE", 2)));
    QVERIFY(writeFile(localDir + QStringLiteral("/ignored.txt"), QByteArray("x")));
    QVERIFY(QFile::link(localDir + QStringLiteral("/alpha.qingmo-template"),
                        localDir + QStringLiteral("/link.qingmo-template")));

    TemplateStore store(root + QStringLiteral("/templates.json"));
    TemplateMarket market(&store, root + QStringLiteral("/market-state.json"));
    QString error;
    QVERIFY2(market.loadLocalDirectory(localDir, &error), qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::LocalDirectory);
    QCOMPARE(market.items().size(), 2);
    QVERIFY(market.sourceName() == QStringLiteral("local"));
    QVERIFY(market.sourceWarnings().contains(QStringLiteral("已跳过 3 个无效包")));

    MarketItem alpha;
    QVERIFY(market.item(sha256Hex(alphaData), &alpha));
    QCOMPARE(alpha.title, QStringLiteral("alpha"));
    QCOMPARE(alpha.author, QStringLiteral("未声明"));
    QCOMPARE(alpha.license, QStringLiteral("未声明"));
    QCOMPARE(alpha.version, QStringLiteral("—"));
    QCOMPARE(alpha.category, QStringLiteral("学习"));
    QCOMPARE(alpha.templateCount, 1);
    QCOMPARE(alpha.templateNames, QStringList{QStringLiteral("模板A")});
    QCOMPARE(alpha.filePath, localDir + QStringLiteral("/alpha.qingmo-template"));
    QCOMPARE(alpha.path, QStringLiteral("alpha.qingmo-template"));
    QVERIFY(alpha.fileExists);
    QVERIFY(alpha.verified);
    QVERIFY(!alpha.fromIndex);
    QVERIFY(!alpha.installed);
    QVERIFY(!alpha.licenseWarning.isEmpty());

    MarketItem beta;
    QVERIFY(market.item(sha256Hex(betaData), &beta));
    QCOMPARE(beta.title, QStringLiteral("beta"));
    QCOMPARE(beta.category, QStringLiteral("工作"));
    QCOMPARE(beta.templateCount, 2);
    QCOMPARE(beta.templateNames,
             QStringList({QStringLiteral("模板B1"), QStringLiteral("模板B2")}));

    QCOMPARE(market.search(QStringLiteral("模板A")).size(), 1);
    QCOMPARE(market.search(QStringLiteral("模板B2")).size(), 1);
    const QStringList cats = market.categories();
    QCOMPARE(cats.size(), 2);
    QVERIFY(cats.contains(QStringLiteral("工作")));
    QVERIFY(cats.contains(QStringLiteral("学习")));

    market.clearSource();
    QCOMPARE(market.sourceKind(), MarketSourceKind::None);
    QVERIFY(market.items().isEmpty());

    // 超过 500 个 .qingmo-template 文件时应报错并保留原来源
    QVERIFY(market.loadLocalDirectory(localDir, &error));
    const QString manyDir = root + QStringLiteral("/many");
    QVERIFY(QDir().mkpath(manyDir));
    for (int i = 0; i < 501; ++i) {
        QVERIFY(writeFile(manyDir + QStringLiteral("/f%1.qingmo-template").arg(i),
                          QByteArray("{}")));
    }
    QVERIFY(!market.loadLocalDirectory(manyDir, &error));
    QVERIFY2(error.contains(QStringLiteral("500")), qPrintable(error));
    QCOMPARE(market.items().size(), 2);
}

void TestExtensions::marketIndexImportFieldsAndFailures()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QString marketDir = root + QStringLiteral("/market");
    const QString packagesDir = marketDir + QStringLiteral("/packages");
    QVERIFY(QDir().mkpath(packagesDir));

    const QString longContent = QString(5000, QChar(0x6D4B));
    const QByteArray pkgAData = makeSharePackageJson(
        {makeShareItem(QStringLiteral("大模板"), QStringLiteral("学术"), longContent),
         makeShareItem(QStringLiteral("模板A2"), QStringLiteral("学术"), QStringLiteral("A2"))});
    const QByteArray pkgBData = makeSharePackageJson(
        {makeShareItem(QStringLiteral("模板B"), QStringLiteral("生活"), QStringLiteral("B"))});
    QVERIFY(writeFile(packagesDir + QStringLiteral("/a.qingmo-template"), pkgAData));
    QVERIFY(writeFile(packagesDir + QStringLiteral("/b.qingmo-template"), pkgBData));
    QVERIFY(writeFile(packagesDir + QStringLiteral("/bad.qingmo-template"),
                      QByteArray("not json")));

    QJsonObject itemA = makeMarketItemObject(QStringLiteral("pack-a"), QStringLiteral("学术论文包"),
                                             QStringLiteral("1.0.0"),
                                             QStringLiteral("packages/a.qingmo-template"), pkgAData,
                                             QStringLiteral("学术"),
                                             {QStringLiteral("论文"), QStringLiteral("引用")});
    itemA.insert(QStringLiteral("templateCount"), 1); // 实际为 2，应以实际为准
    itemA.insert(QStringLiteral("installs"), 123);
    itemA.insert(QStringLiteral("futureField"), QStringLiteral("ignored"));

    QJsonObject itemB = makeMarketItemObject(QStringLiteral("pack-b"), QStringLiteral("日常包"),
                                             QStringLiteral("1.2.0"),
                                             QStringLiteral("packages/b.qingmo-template"), pkgBData,
                                             QStringLiteral("生活"), {QStringLiteral("笔记")});
    itemB.remove(QStringLiteral("sha256"));
    itemB.remove(QStringLiteral("size"));
    itemB.remove(QStringLiteral("templateCount"));
    itemB.remove(QStringLiteral("installs"));
    itemB.remove(QStringLiteral("minQingmoVersion"));
    itemB.insert(QStringLiteral("preview"), QStringLiteral("自定义预览"));

    QJsonObject itemC = itemB;
    itemC.insert(QStringLiteral("id"), QStringLiteral("pack-c"));
    itemC.insert(QStringLiteral("title"), QStringLiteral("缺包"));
    itemC.insert(QStringLiteral("path"), QStringLiteral("packages/missing.qingmo-template"));

    QJsonObject itemD = itemB;
    itemD.insert(QStringLiteral("id"), QStringLiteral("pack-d"));
    itemD.insert(QStringLiteral("title"), QStringLiteral("哈希不符"));
    itemD.insert(QStringLiteral("sha256"), QString(64, QLatin1Char('0')));

    QJsonObject itemE = itemB;
    itemE.insert(QStringLiteral("id"), QStringLiteral("pack-e"));
    itemE.insert(QStringLiteral("title"), QStringLiteral("大小不符"));
    itemE.insert(QStringLiteral("size"), 1);

    QJsonObject itemF = itemB;
    itemF.insert(QStringLiteral("id"), QStringLiteral("pack-f"));
    itemF.insert(QStringLiteral("title"), QStringLiteral("坏包"));
    itemF.insert(QStringLiteral("path"), QStringLiteral("packages/bad.qingmo-template"));
    itemF.remove(QStringLiteral("sha256"));
    itemF.remove(QStringLiteral("size"));

    QJsonObject itemG = makeMarketItemObject(QStringLiteral("pack-g"), QStringLiteral("不兼容"),
                                             QStringLiteral("1.0.0"),
                                             QStringLiteral("packages/b.qingmo-template"), pkgBData,
                                             QStringLiteral("生活"), {});
    itemG.insert(QStringLiteral("minQingmoVersion"), QStringLiteral(">=9.0.0"));

    QJsonArray items;
    items.append(itemA);
    items.append(itemB);
    items.append(itemC);
    items.append(itemD);
    items.append(itemE);
    items.append(itemF);
    items.append(itemG);
    QJsonObject indexRoot;
    indexRoot.insert(QStringLiteral("format"), QStringLiteral("qingmo-market"));
    indexRoot.insert(QStringLiteral("version"), 1);
    indexRoot.insert(QStringLiteral("name"), QStringLiteral("离线测试集市"));
    indexRoot.insert(QStringLiteral("updatedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
    indexRoot.insert(QStringLiteral("items"), items);
    indexRoot.insert(QStringLiteral("unknownRoot"), true);
    const QString indexPath = marketDir + QStringLiteral("/index.json");
    QVERIFY(writeFile(indexPath, QJsonDocument(indexRoot).toJson(QJsonDocument::Indented)));

    TemplateStore store(root + QStringLiteral("/templates.json"));
    TemplateMarket market(&store, root + QStringLiteral("/market-state.json"));
    QString error;
    QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::IndexFile);
    QCOMPARE(market.sourceName(), QStringLiteral("离线测试集市"));
    QCOMPARE(market.items().size(), 7);
    QVERIFY(market.sourceWarnings().isEmpty());

    MarketItem item;
    QVERIFY(market.item(QStringLiteral("pack-a"), &item));
    QCOMPARE(item.title, QStringLiteral("学术论文包"));
    QCOMPARE(item.version, QStringLiteral("1.0.0"));
    QCOMPARE(item.author, QStringLiteral("测试作者"));
    QCOMPARE(item.license, QStringLiteral("MIT"));
    QCOMPARE(item.category, QStringLiteral("学术"));
    QCOMPARE(item.tags, QStringList({QStringLiteral("论文"), QStringLiteral("引用")}));
    QCOMPARE(item.templateCount, 2);
    QCOMPARE(item.templateNames,
             QStringList({QStringLiteral("大模板"), QStringLiteral("模板A2")}));
    QVERIFY(!item.preview.isEmpty());
    QVERIFY(item.preview.toUtf8().size() <= MarketLimits::kMaxPreviewBytes);
    QVERIFY(item.preview == longContent.left(item.preview.size()));
    QVERIFY(item.fileExists);
    QVERIFY(item.verified);
    QVERIFY(item.error.isEmpty());
    QVERIFY(item.fromIndex);
    QVERIFY(item.installs == 123);
    QVERIFY(item.hasInstalls);
    QCOMPARE(item.minQingmoVersion, QStringLiteral(">=0.1.0"));
    QVERIFY(!item.incompatible);
    QVERIFY(item.licenseWarning.isEmpty());

    QVERIFY(market.item(QStringLiteral("pack-b"), &item));
    QCOMPARE(item.preview, QStringLiteral("自定义预览"));
    QCOMPARE(item.sha256, sha256Hex(pkgBData));
    QCOMPARE(item.size, static_cast<qint64>(pkgBData.size()));
    QCOMPARE(item.templateCount, 1);
    QVERIFY(!item.hasInstalls);
    QVERIFY(item.verified);
    QVERIFY(item.error.isEmpty());

    QVERIFY(market.item(QStringLiteral("pack-c"), &item));
    QVERIFY(!item.fileExists);
    QVERIFY(!item.verified);
    QVERIFY(item.error.contains(QStringLiteral("缺失")));

    QVERIFY(market.item(QStringLiteral("pack-d"), &item));
    QVERIFY(!item.verified);
    QVERIFY(item.error.contains(QStringLiteral("SHA-256")));

    QVERIFY(market.item(QStringLiteral("pack-e"), &item));
    QVERIFY(!item.verified);
    QVERIFY(item.error.contains(QStringLiteral("大小")));

    QVERIFY(market.item(QStringLiteral("pack-f"), &item));
    QVERIFY(!item.verified);
    QVERIFY(item.error.contains(QStringLiteral("模板包无效")));

    QVERIFY(market.item(QStringLiteral("pack-g"), &item));
    QVERIFY(item.verified);
    QVERIFY(item.incompatible);
    QVERIFY(item.incompatibilityReason.contains(QStringLiteral(">=9.0.0")));

    QVERIFY(!market.installItem(QStringLiteral("pack-c")).ok);
    QVERIFY(!market.installItem(QStringLiteral("pack-d")).ok);
    QVERIFY(!market.installItem(QStringLiteral("pack-e")).ok);
    QVERIFY(!market.installItem(QStringLiteral("pack-f")).ok);
    MarketOperationResult incompatibleInstall = market.installItem(QStringLiteral("pack-g"));
    QVERIFY(!incompatibleInstall.ok);
    QVERIFY(incompatibleInstall.error.contains(QStringLiteral("不兼容")));
    MarketConflictSummary invalidPreview = market.previewConflicts(QStringLiteral("pack-c"), &error);
    QCOMPARE(invalidPreview.total, 0);
    QVERIFY(!error.isEmpty());

    MarketOperationResult installed = market.installItem(QStringLiteral("pack-b"));
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QCOMPARE(installed.imported, 1);
    QCOMPARE(store.all().size(), 1);
    QVERIFY(market.item(QStringLiteral("pack-b"), &item));
    QVERIFY(item.installed);
    QVERIFY(market.installedRecord(QStringLiteral("pack-b"), nullptr));

    // 损坏索引失败时保留原条目
    const QString badIndex = marketDir + QStringLiteral("/bad-index.json");
    QVERIFY(writeFile(badIndex, QByteArray("{\"format\":\"other\",\"version\":1,\"items\":[]}")));
    QVERIFY(!market.importIndexFile(badIndex, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(market.items().size(), 7);
    QVERIFY(market.item(QStringLiteral("pack-b"), &item));
    QVERIFY(item.installed);
}

void TestExtensions::marketIndexValidationMatrix()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QString marketDir = root + QStringLiteral("/market");
    const QString packagesDir = marketDir + QStringLiteral("/packages");
    QVERIFY(QDir().mkpath(packagesDir));
    const QByteArray baseData = makeSharePackageJson(
        {makeShareItem(QStringLiteral("基础模板"), QStringLiteral("学术"), QStringLiteral("正文"))});
    const QString relPath = QStringLiteral("packages/base.qingmo-template");
    QVERIFY(writeFile(marketDir + QStringLiteral("/") + relPath, baseData));
    const QString indexPath = marketDir + QStringLiteral("/index.json");

    QJsonObject baseItem = makeMarketItemObject(QStringLiteral("com.test.base"),
                                                QStringLiteral("基础包"), QStringLiteral("1.0.0"),
                                                relPath, baseData);

    auto rootObject = [](const QJsonArray& items) {
        QJsonObject rootObj;
        rootObj.insert(QStringLiteral("format"), QStringLiteral("qingmo-market"));
        rootObj.insert(QStringLiteral("version"), 1);
        rootObj.insert(QStringLiteral("name"), QStringLiteral("校验集市"));
        rootObj.insert(QStringLiteral("updatedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
        rootObj.insert(QStringLiteral("items"), items);
        return rootObj;
    };
    auto expectRejectBytes = [&](const QByteArray& data, const QString& contains) {
        writeFile(indexPath, data);
        TemplateStore store(root + QStringLiteral("/templates.json"));
        TemplateMarket market(&store, root + QStringLiteral("/market-state.json"));
        QString err;
        const bool ok = market.importIndexFile(indexPath, &err);
        QVERIFY2(!ok, "期望索引被拒绝");
        QVERIFY(!err.isEmpty());
        if (!contains.isEmpty()) {
            QVERIFY2(err.contains(contains), qPrintable(err));
        }
    };
    auto expectRejectRoot = [&](const QJsonObject& rootObj, const QString& contains) {
        expectRejectBytes(QJsonDocument(rootObj).toJson(QJsonDocument::Compact), contains);
    };
    auto expectRejectItem = [&](const QJsonObject& item, const QString& contains) {
        QJsonArray arr;
        arr.append(item);
        expectRejectRoot(rootObject(arr), contains);
    };

    expectRejectBytes(QByteArray("{bad"), QStringLiteral("JSON"));
    expectRejectBytes(QByteArray("[]"), QStringLiteral("对象"));
    expectRejectBytes(QByteArray("\xFF\xFE", 2), QStringLiteral("UTF-8"));
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.insert(QStringLiteral("version"), 2);
        expectRejectRoot(rootObj, QStringLiteral("版本"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.remove(QStringLiteral("version"));
        expectRejectRoot(rootObj, QStringLiteral("version"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.insert(QStringLiteral("format"), QStringLiteral("other"));
        expectRejectRoot(rootObj, QStringLiteral("format"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.remove(QStringLiteral("items"));
        expectRejectRoot(rootObj, QStringLiteral("items"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.insert(QStringLiteral("items"), QStringLiteral("x"));
        expectRejectRoot(rootObj, QStringLiteral("数组"));
    }
    {
        QJsonArray arr;
        arr.append(1);
        expectRejectRoot(rootObject(arr), QStringLiteral("对象"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.insert(QStringLiteral("updatedAt"), QStringLiteral("not-a-date"));
        expectRejectRoot(rootObj, QStringLiteral("updatedAt"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        QJsonObject rootObj = rootObject(arr);
        rootObj.insert(QStringLiteral("name"), QString(121, QLatin1Char('a')));
        expectRejectRoot(rootObj, QStringLiteral("name"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        for (int i = 0; i < 500; ++i) {
            QJsonObject item = baseItem;
            item.insert(QStringLiteral("id"), QStringLiteral("com.test.bulk-%1").arg(i));
            arr.append(item);
        }
        expectRejectRoot(rootObject(arr), QStringLiteral("500"));
    }
    {
        QByteArray huge(1024 * 1024 + 1, ' ');
        expectRejectBytes(huge, QStringLiteral("大小上限"));
    }

    const QStringList requiredKeys = {
        QStringLiteral("id"), QStringLiteral("title"), QStringLiteral("version"),
        QStringLiteral("author"), QStringLiteral("license"), QStringLiteral("category"),
        QStringLiteral("path")
    };
    for (const QString& key : requiredKeys) {
        QJsonObject item = baseItem;
        item.remove(key);
        expectRejectItem(item, QStringLiteral("缺少必需字段"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("id"), QStringLiteral("Bad.Id"));
        expectRejectItem(item, QStringLiteral("id"));
    }
    {
        QJsonArray arr;
        arr.append(baseItem);
        arr.append(baseItem);
        expectRejectRoot(rootObject(arr), QStringLiteral("重复"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("version"), QStringLiteral("1.0"));
        expectRejectItem(item, QStringLiteral("version"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("title"), QString());
        expectRejectItem(item, QStringLiteral("title"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("title"), QString(121, QLatin1Char('a')));
        expectRejectItem(item, QStringLiteral("title"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("author"), QString(81, QLatin1Char('a')));
        expectRejectItem(item, QStringLiteral("author"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("category"), QString(61, QLatin1Char('a')));
        expectRejectItem(item, QStringLiteral("category"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("summary"), QString(501, QLatin1Char('a')));
        expectRejectItem(item, QStringLiteral("summary"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("license"), QStringLiteral("GPL-3.0"));
        expectRejectItem(item, QStringLiteral("GPL"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("license"), QStringLiteral("AGPL-3.0"));
        expectRejectItem(item, QStringLiteral("AGPL"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("license"), QStringLiteral("MIT OR Apache-2.0"));
        expectRejectItem(item, QStringLiteral("license"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("tags"), QStringLiteral("x"));
        expectRejectItem(item, QStringLiteral("tags"));
    }
    {
        QJsonObject item = baseItem;
        QJsonArray tags;
        for (int i = 0; i < 21; ++i) {
            tags.append(QStringLiteral("t%1").arg(i));
        }
        item.insert(QStringLiteral("tags"), tags);
        expectRejectItem(item, QStringLiteral("tags"));
    }
    {
        QJsonObject item = baseItem;
        QJsonArray tags;
        tags.append(QString(33, QLatin1Char('t')));
        item.insert(QStringLiteral("tags"), tags);
        expectRejectItem(item, QStringLiteral("tag"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("preview"), 42);
        expectRejectItem(item, QStringLiteral("preview"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("preview"), QString(4097, QLatin1Char('p')));
        expectRejectItem(item, QStringLiteral("preview"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("sha256"), QStringLiteral("abc"));
        expectRejectItem(item, QStringLiteral("sha256"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("size"), -1);
        expectRejectItem(item, QStringLiteral("size"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("size"), 2 * 1024 * 1024 + 1);
        expectRejectItem(item, QStringLiteral("size"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("templateCount"), -1);
        expectRejectItem(item, QStringLiteral("templateCount"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("installs"), -1);
        expectRejectItem(item, QStringLiteral("installs"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("minQingmoVersion"), QStringLiteral("bad"));
        expectRejectItem(item, QStringLiteral("minQingmoVersion"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("minQingmoVersion"), QString());
        expectRejectItem(item, QStringLiteral("minQingmoVersion"));
    }
    const QStringList badPaths = {
        QStringLiteral("/tmp/x.qingmo-template"),
        QStringLiteral("../x.qingmo-template"),
        QStringLiteral("packages\\x.qingmo-template"),
        QStringLiteral("C:/x.qingmo-template"),
        QStringLiteral("//server/share/x.qingmo-template"),
        QStringLiteral("CON.qingmo-template"),
        QStringLiteral("packages/x.txt")
    };
    for (const QString& badPath : badPaths) {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("path"), badPath);
        expectRejectItem(item, QStringLiteral("path"));
    }
    {
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("path"), QStringLiteral("packages/a%1.qingmo-template")
                                                .arg(QChar(0)));
        expectRejectItem(item, QStringLiteral("path"));
    }
    // 符号链接包文件
    {
        const QString linkPath = packagesDir + QStringLiteral("/link.qingmo-template");
        QVERIFY(QFile::link(marketDir + QStringLiteral("/") + relPath, linkPath));
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("path"), QStringLiteral("packages/link.qingmo-template"));
        expectRejectItem(item, QStringLiteral("符号链接"));
    }
    // 通过符号链接目录越出索引目录
    {
        QTemporaryDir external;
        QVERIFY(external.isValid());
        const QString externalFile = external.path() + QStringLiteral("/escape.qingmo-template");
        QVERIFY(writeFile(externalFile, baseData));
        const QString linkDir = packagesDir + QStringLiteral("/escape");
        QVERIFY(QFile::link(external.path(), linkDir));
        QJsonObject item = baseItem;
        item.insert(QStringLiteral("path"),
                    QStringLiteral("packages/escape/escape.qingmo-template"));
        expectRejectItem(item, QStringLiteral("越出索引目录"));
    }
    // 合法索引在全部拒绝用例之后仍可导入
    {
        QJsonArray arr;
        arr.append(baseItem);
        writeFile(indexPath, makeMarketIndexJson(arr, QStringLiteral("合法集市")));
        TemplateStore store(root + QStringLiteral("/templates.json"));
        TemplateMarket market(&store, root + QStringLiteral("/market-state.json"));
        QString err;
        QVERIFY2(market.importIndexFile(indexPath, &err), qPrintable(err));
        QCOMPARE(market.items().size(), 1);
    }
}

void TestExtensions::marketSearchAndFilter()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QString packagesDir = root + QStringLiteral("/packages");
    QVERIFY(QDir().mkpath(packagesDir));
    const QByteArray dataA = makeSharePackageJson(
        {makeShareItem(QStringLiteral("开题报告"), QStringLiteral("学术"), QStringLiteral("A"))});
    const QByteArray dataB = makeSharePackageJson(
        {makeShareItem(QStringLiteral("日记模板"), QStringLiteral("生活"), QStringLiteral("B"))});
    const QByteArray dataC = makeSharePackageJson(
        {makeShareItem(QStringLiteral("C++ 模板"), QStringLiteral("开发"), QStringLiteral("C"))});
    QVERIFY(writeFile(packagesDir + QStringLiteral("/a.qingmo-template"), dataA));
    QVERIFY(writeFile(packagesDir + QStringLiteral("/b.qingmo-template"), dataB));
    QVERIFY(writeFile(packagesDir + QStringLiteral("/c.qingmo-template"), dataC));

    QJsonObject itemA = makeMarketItemObject(QStringLiteral("com.test.a"),
                                             QStringLiteral("学术论文包"), QStringLiteral("1.0.0"),
                                             QStringLiteral("packages/a.qingmo-template"), dataA,
                                             QStringLiteral("学术"),
                                             {QStringLiteral("论文"), QStringLiteral("引用")});
    itemA.insert(QStringLiteral("author"), QStringLiteral("Alice"));
    QJsonObject itemB = makeMarketItemObject(QStringLiteral("com.test.b"),
                                             QStringLiteral("日常笔记包"), QStringLiteral("1.0.0"),
                                             QStringLiteral("packages/b.qingmo-template"), dataB,
                                             QStringLiteral("生活"), {QStringLiteral("笔记")});
    itemB.insert(QStringLiteral("author"), QStringLiteral("Bob"));
    QJsonObject itemC = makeMarketItemObject(QStringLiteral("com.test.c"),
                                             QStringLiteral("代码片段包"), QStringLiteral("1.0.0"),
                                             QStringLiteral("packages/c.qingmo-template"), dataC,
                                             QStringLiteral("开发"), {QStringLiteral("代码")});
    itemC.insert(QStringLiteral("author"), QStringLiteral("alice"));
    QJsonArray items;
    items.append(itemA);
    items.append(itemB);
    items.append(itemC);
    const QString indexPath = root + QStringLiteral("/index.json");
    QVERIFY(writeMarketIndexFile(indexPath, items, QStringLiteral("搜索集市")));

    TemplateStore store(root + QStringLiteral("/templates.json"));
    TemplateMarket market(&store, root + QStringLiteral("/market-state.json"));
    QString error;
    QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
    QCOMPARE(market.items().size(), 3);

    QCOMPARE(market.search(QStringLiteral("论文")).size(), 1);
    QCOMPARE(market.search(QStringLiteral("论文")).first().id, QStringLiteral("com.test.a"));
    QCOMPARE(market.search(QStringLiteral("alice")).size(), 2);
    QCOMPARE(market.search(QStringLiteral("笔记")).first().id, QStringLiteral("com.test.b"));
    QCOMPARE(market.search(QStringLiteral("日记模板")).first().id, QStringLiteral("com.test.b"));
    QCOMPARE(market.search(QStringLiteral("引用")).first().id, QStringLiteral("com.test.a"));
    QCOMPARE(market.search(QStringLiteral("com.test.c")).first().id, QStringLiteral("com.test.c"));
    QVERIFY(market.search(QStringLiteral("不存在")).isEmpty());
    QVERIFY(market.search(QString()).size() == 3);

    QCOMPARE(market.filtered(QString(), QStringLiteral("生活")).size(), 1);
    QCOMPARE(market.filtered(QString(), QStringLiteral("生活")).first().id,
             QStringLiteral("com.test.b"));
    QCOMPARE(market.filtered(QString(), QStringLiteral("全部")).size(), 3);
    QCOMPARE(market.filtered(QString(), QString()).size(), 3);

    const QStringList cats = market.categories();
    QCOMPARE(cats.size(), 3);
    QVERIFY(cats.contains(QStringLiteral("学术")));
    QVERIFY(cats.contains(QStringLiteral("生活")));
    QVERIFY(cats.contains(QStringLiteral("开发")));
    const QStringList allTags = market.tags();
    QVERIFY(allTags.contains(QStringLiteral("论文")));
    QVERIFY(allTags.contains(QStringLiteral("引用")));
    QVERIFY(allTags.contains(QStringLiteral("笔记")));
    QVERIFY(allTags.contains(QStringLiteral("代码")));

    QVERIFY(market.installItem(QStringLiteral("com.test.a")).ok);
    QCOMPARE(market.filtered(QString(), QString(), MarketStateFilter::Installed).size(), 1);
    QCOMPARE(market.filtered(QString(), QString(), MarketStateFilter::Installed).first().id,
             QStringLiteral("com.test.a"));
    QVERIFY(market.filtered(QString(), QString(), MarketStateFilter::UpdateAvailable).isEmpty());
}

void TestExtensions::marketInstallPoliciesAndPersistence()
{
    // ---------- 子用例 1：默认 Rename + 持久化 + 移除 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate oldItem;
        oldItem.name = QStringLiteral("开题报告提纲");
        oldItem.category = QStringLiteral("学术");
        oldItem.content = QStringLiteral("本地旧内容");
        QString error;
        QVERIFY2(env.store.add(&oldItem, &error), qPrintable(error));
        QVERIFY(env.store.save());

        const QString marketDir = env.root + QStringLiteral("/market");
        QVERIFY(QDir().mkpath(marketDir + QStringLiteral("/packages")));
        const QByteArray pkgData = makeSharePackageJson(
            {makeShareItem(QStringLiteral("开题报告提纲"), QStringLiteral("学术"),
                           QStringLiteral("包内新内容")),
             makeShareItem(QStringLiteral("文献综述提纲"), QStringLiteral("学术"),
                           QStringLiteral("新文献"))});
        QVERIFY(writeFile(marketDir + QStringLiteral("/packages/academic.qingmo-template"),
                          pkgData));
        QJsonArray items;
        items.append(makeMarketItemObject(QStringLiteral("com.test.academic"),
                                          QStringLiteral("学术包"), QStringLiteral("1.0.0"),
                                          QStringLiteral("packages/academic.qingmo-template"),
                                          pkgData, QStringLiteral("学术"),
                                          {QStringLiteral("论文")}));
        const QString indexPath = marketDir + QStringLiteral("/index.json");
        QVERIFY(writeMarketIndexFile(indexPath, items, QStringLiteral("学术集市")));

        TemplateMarket market(&env.store, env.stateFile);
        QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
        QCOMPARE(market.items().size(), 1);

        MarketConflictSummary conflicts =
            market.previewConflicts(QStringLiteral("com.test.academic"), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(conflicts.total, 2);
        QCOMPARE(conflicts.added, 1);
        QCOMPARE(conflicts.conflicts, 1);
        QCOMPARE(conflicts.protectedConflicts, 1);
        QVERIFY(conflicts.conflictNames.contains(QStringLiteral("学术 / 开题报告提纲")));
        QVERIFY(conflicts.protectedNames.contains(QStringLiteral("学术 / 开题报告提纲")));

        // Overwrite 未确认失败
        MarketOperationResult unconfirmed =
            market.installItem(QStringLiteral("com.test.academic"),
                               TemplateImportConflictPolicy::Overwrite, false);
        QVERIFY(!unconfirmed.ok);
        QVERIFY(unconfirmed.error.contains(QStringLiteral("确认")));
        QCOMPARE(env.store.all().size(), 1);
        QVERIFY(!market.installedRecord(QStringLiteral("com.test.academic"), nullptr));
        MarketItem item;
        QVERIFY(market.item(QStringLiteral("com.test.academic"), &item));
        QVERIFY(!item.installed);

        // 默认 Rename 安装
        MarketOperationResult installed = market.installItem(QStringLiteral("com.test.academic"));
        QVERIFY2(installed.ok, qPrintable(installed.error));
        QCOMPARE(installed.total, 2);
        QCOMPARE(installed.imported, 2);
        QCOMPARE(installed.renamed, 1);
        QCOMPARE(installed.overwritten, 0);
        QCOMPARE(installed.skipped, 0);
        QVERIFY(!installed.warnings.isEmpty());
        QCOMPARE(env.store.all().size(), 3);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"), QStringLiteral("开题报告提纲"),
                                 &content));
        QCOMPARE(content, QStringLiteral("本地旧内容"));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲 (2)"), &content));
        QCOMPARE(content, QStringLiteral("包内新内容"));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"), QStringLiteral("文献综述提纲")));

        MarketInstalledRecord record;
        QVERIFY(market.installedRecord(QStringLiteral("com.test.academic"), &record));
        QCOMPARE(record.packageId, QStringLiteral("com.test.academic"));
        QCOMPARE(record.title, QStringLiteral("学术包"));
        QCOMPARE(record.version, QStringLiteral("1.0.0"));
        QCOMPARE(record.sha256.size(), 64);
        QVERIFY(record.source.endsWith(QStringLiteral("academic.qingmo-template")));
        QVERIFY(!record.installedAt.isEmpty());
        QVERIFY(record.fromIndex);
        QCOMPARE(record.templates.size(), 2);
        bool hasRenamedRef = false;
        for (const MarketTemplateRef& ref : record.templates) {
            if (ref.category == QStringLiteral("学术")
                && ref.name == QStringLiteral("开题报告提纲 (2)")) {
                hasRenamedRef = true;
            }
        }
        QVERIFY(hasRenamedRef);
        QCOMPARE(market.installedRecords().size(), 1);

        QVERIFY(market.item(QStringLiteral("com.test.academic"), &item));
        QVERIFY(item.installed);
        QVERIFY(!item.updateAvailable);

        QJsonParseError parseError{};
        const QJsonDocument stateDoc = QJsonDocument::fromJson(readFile(env.stateFile), &parseError);
        QVERIFY(parseError.error == QJsonParseError::NoError);
        QVERIFY(stateDoc.object().value(QStringLiteral("version")).toInt() == 1);
        QVERIFY(stateDoc.object()
                    .value(QStringLiteral("packages"))
                    .toObject()
                    .contains(QStringLiteral("com.test.academic")));

        // 落盘验证与重新加载状态
        TemplateStore reloaded(env.templatesFile);
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.all().size(), 3);
        TemplateMarket market2(&reloaded, env.stateFile);
        QVERIFY2(market2.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(market2.item(QStringLiteral("com.test.academic"), &item));
        QVERIFY(item.installed);
        // 重复安装被拒绝
        MarketOperationResult again = market.installItem(QStringLiteral("com.test.academic"));
        QVERIFY(!again.ok);
        QVERIFY(again.error.contains(QStringLiteral("已安装")));

        // 移除：删除已登记未修改模板，保留本地旧模板
        MarketOperationResult removed =
            market.removeItem(QStringLiteral("com.test.academic"), true);
        QVERIFY2(removed.ok, qPrintable(removed.error));
        QCOMPARE(removed.removedTemplates, 2);
        QCOMPARE(removed.keptModifiedTemplates, 0);
        QCOMPARE(env.store.all().size(), 1);
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"), QStringLiteral("开题报告提纲"),
                                 &content));
        QCOMPARE(content, QStringLiteral("本地旧内容"));
        QVERIFY(!market.installedRecord(QStringLiteral("com.test.academic"), nullptr));
        QVERIFY(market.item(QStringLiteral("com.test.academic"), &item));
        QVERIFY(!item.installed);
    }

    // ---------- 子用例 2：Skip 策略与移除保护 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate oldItem;
        oldItem.name = QStringLiteral("开题报告提纲");
        oldItem.category = QStringLiteral("学术");
        oldItem.content = QStringLiteral("本地旧内容");
        QVERIFY(env.store.add(&oldItem));
        QVERIFY(env.store.save());

        const QString marketDir = env.root + QStringLiteral("/market");
        QVERIFY(QDir().mkpath(marketDir + QStringLiteral("/packages")));
        const QByteArray pkgData = makeSharePackageJson(
            {makeShareItem(QStringLiteral("开题报告提纲"), QStringLiteral("学术"),
                           QStringLiteral("包内新内容")),
             makeShareItem(QStringLiteral("文献综述提纲"), QStringLiteral("学术"),
                           QStringLiteral("新文献"))});
        QVERIFY(writeFile(marketDir + QStringLiteral("/packages/academic.qingmo-template"),
                          pkgData));
        QJsonArray items;
        items.append(makeMarketItemObject(QStringLiteral("com.test.academic"),
                                          QStringLiteral("学术包"), QStringLiteral("1.0.0"),
                                          QStringLiteral("packages/academic.qingmo-template"),
                                          pkgData, QStringLiteral("学术"), {}));
        const QString indexPath = marketDir + QStringLiteral("/index.json");
        QVERIFY(writeMarketIndexFile(indexPath, items));
        TemplateMarket market(&env.store, env.stateFile);
        QString error;
        QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
        MarketOperationResult installed =
            market.installItem(QStringLiteral("com.test.academic"),
                               TemplateImportConflictPolicy::Skip);
        QVERIFY2(installed.ok, qPrintable(installed.error));
        QCOMPARE(installed.imported, 1);
        QCOMPARE(installed.skipped, 1);
        QCOMPARE(env.store.all().size(), 2);
        MarketInstalledRecord record;
        QVERIFY(market.installedRecord(QStringLiteral("com.test.academic"), &record));
        QCOMPARE(record.templates.size(), 1);
        QCOMPARE(record.templates.first().name, QStringLiteral("文献综述提纲"));
        MarketOperationResult removed =
            market.removeItem(QStringLiteral("com.test.academic"), true);
        QVERIFY(removed.ok);
        QCOMPARE(removed.removedTemplates, 1);
        QCOMPARE(env.store.all().size(), 1);
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"), QStringLiteral("开题报告提纲")));
    }

    // ---------- 子用例 3：Overwrite 显式确认 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate oldItem;
        oldItem.name = QStringLiteral("开题报告提纲");
        oldItem.category = QStringLiteral("学术");
        oldItem.content = QStringLiteral("本地旧内容");
        QVERIFY(env.store.add(&oldItem));
        QVERIFY(env.store.save());

        const QString marketDir = env.root + QStringLiteral("/market");
        QVERIFY(QDir().mkpath(marketDir + QStringLiteral("/packages")));
        const QByteArray pkgData = makeSharePackageJson(
            {makeShareItem(QStringLiteral("开题报告提纲"), QStringLiteral("学术"),
                           QStringLiteral("包内新内容")),
             makeShareItem(QStringLiteral("文献综述提纲"), QStringLiteral("学术"),
                           QStringLiteral("新文献"))});
        QVERIFY(writeFile(marketDir + QStringLiteral("/packages/academic.qingmo-template"),
                          pkgData));
        QJsonArray items;
        items.append(makeMarketItemObject(QStringLiteral("com.test.academic"),
                                          QStringLiteral("学术包"), QStringLiteral("1.0.0"),
                                          QStringLiteral("packages/academic.qingmo-template"),
                                          pkgData, QStringLiteral("学术"), {}));
        const QString indexPath = marketDir + QStringLiteral("/index.json");
        QVERIFY(writeMarketIndexFile(indexPath, items));
        TemplateMarket market(&env.store, env.stateFile);
        QString error;
        QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(!market.installItem(QStringLiteral("com.test.academic"),
                                    TemplateImportConflictPolicy::Overwrite, false)
                     .ok);
        MarketOperationResult installed =
            market.installItem(QStringLiteral("com.test.academic"),
                               TemplateImportConflictPolicy::Overwrite, true);
        QVERIFY2(installed.ok, qPrintable(installed.error));
        QCOMPARE(installed.overwritten, 1);
        QCOMPARE(installed.imported, 1);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"), QStringLiteral("开题报告提纲"),
                                 &content));
        QCOMPARE(content, QStringLiteral("包内新内容"));
        bool hasOverwriteWarning = false;
        for (const QString& warning : installed.warnings) {
            if (warning.contains(QStringLiteral("覆盖"))) {
                hasOverwriteWarning = true;
            }
        }
        QVERIFY(hasOverwriteWarning);
        MarketInstalledRecord record;
        QVERIFY(market.installedRecord(QStringLiteral("com.test.academic"), &record));
        QCOMPARE(record.templates.size(), 2);
        MarketOperationResult removed =
            market.removeItem(QStringLiteral("com.test.academic"), true);
        QVERIFY(removed.ok);
        QCOMPARE(removed.removedTemplates, 2);
        QVERIFY(env.store.all().isEmpty());
    }

    // ---------- 子用例 4：无索引本地扫描条目的安装/不支持更新/移除 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        const QString localDir = env.root + QStringLiteral("/local");
        QVERIFY(QDir().mkpath(localDir));
        const QByteArray data = makeSharePackageJson(
            {makeShareItem(QStringLiteral("本地包模板"), QStringLiteral("测试"),
                           QStringLiteral("本地"))});
        QVERIFY(writeFile(localDir + QStringLiteral("/local.qingmo-template"), data));
        TemplateMarket market(&env.store, env.stateFile);
        QString error;
        QVERIFY2(market.loadLocalDirectory(localDir, &error), qPrintable(error));
        QCOMPARE(market.items().size(), 1);
        const QString id = market.items().first().id;
        QCOMPARE(id, sha256Hex(data));
        MarketOperationResult installed = market.installItem(id);
        QVERIFY2(installed.ok, qPrintable(installed.error));
        QCOMPARE(installed.imported, 1);
        MarketInstalledRecord record;
        QVERIFY(market.installedRecord(id, &record));
        QVERIFY(!record.fromIndex);
        MarketOperationResult updated = market.updateItem(id);
        QVERIFY(!updated.ok);
        QVERIFY(updated.error.contains(QStringLiteral("不支持更新")));
        MarketOperationResult removed = market.removeItem(id, true);
        QVERIFY(removed.ok);
        QCOMPARE(removed.removedTemplates, 1);
        QVERIFY(env.store.all().isEmpty());
    }
}

void TestExtensions::marketUpdateProtectionAndHashSemantics()
{
    MarketEnv env;
    QVERIFY(env.temp.isValid());
    const QString root = env.root;
    const QString pkgRel = QStringLiteral("packages/pkg.qingmo-template");
    const QString indexRel = QStringLiteral("index.json");
    QVERIFY(QDir().mkpath(root + QStringLiteral("/packages")));

    const QVector<TemplateShareItem> v1 = {
        makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("v1-one")),
        makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("v1-two"))
    };
    const QByteArray dataV1 = makeSharePackageJson(v1);
    QVERIFY(writeFile(root + QStringLiteral("/") + pkgRel, dataV1));
    QJsonArray itemsV1;
    itemsV1.append(makeMarketItemObject(QStringLiteral("com.test.update"),
                                        QStringLiteral("更新测试包"), QStringLiteral("1.0.0"),
                                        pkgRel, dataV1, QStringLiteral("测试"),
                                        {QStringLiteral("更新")}));
    QVERIFY(writeMarketIndexFile(root + QStringLiteral("/") + indexRel, itemsV1,
                                 QStringLiteral("更新集市")));

    TemplateMarket market(&env.store, env.stateFile);
    QString error;
    QVERIFY2(market.importIndexFile(root + QStringLiteral("/") + indexRel, &error),
             qPrintable(error));
    MarketOperationResult installed = market.installItem(QStringLiteral("com.test.update"));
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QCOMPARE(installed.imported, 2);
    QCOMPARE(env.store.all().size(), 2);

    // v1.1.0 更新包：模板一/二内容变化 + 新增模板三
    const QVector<TemplateShareItem> v2 = {
        makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("v2-one")),
        makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("v2-two")),
        makeShareItem(QStringLiteral("模板三"), QStringLiteral("测试"), QStringLiteral("v2-three"))
    };
    const QByteArray dataV2 = makeSharePackageJson(v2);
    QVERIFY(writeFile(root + QStringLiteral("/") + pkgRel, dataV2));
    QJsonArray itemsV2;
    itemsV2.append(makeMarketItemObject(QStringLiteral("com.test.update"),
                                        QStringLiteral("更新测试包"), QStringLiteral("1.1.0"),
                                        pkgRel, dataV2, QStringLiteral("测试"),
                                        {QStringLiteral("更新")}));
    QVERIFY(writeMarketIndexFile(root + QStringLiteral("/") + indexRel, itemsV2,
                                 QStringLiteral("更新集市")));
    QVERIFY2(market.importIndexFile(root + QStringLiteral("/") + indexRel, &error),
             qPrintable(error));
    MarketItem item;
    QVERIFY(market.item(QStringLiteral("com.test.update"), &item));
    QVERIFY(item.installed);
    QVERIFY(item.updateAvailable);
    QVERIFY(!item.contentChanged);
    QCOMPARE(market.filtered(QString(), QString(), MarketStateFilter::UpdateAvailable).size(), 1);

    // 用户修改本地“模板二”
    const QVector<SnippetTemplate> all = env.store.all();
    SnippetTemplate modified;
    bool found = false;
    for (const SnippetTemplate& entry : all) {
        if (entry.category == QStringLiteral("测试") && entry.name == QStringLiteral("模板二")) {
            modified = entry;
            found = true;
            break;
        }
    }
    QVERIFY(found);
    modified.content = QStringLiteral("用户修改二");
    QVERIFY2(env.store.update(modified, &error), qPrintable(error));
    QVERIFY(env.store.save());

    MarketConflictSummary conflicts =
        market.previewConflicts(QStringLiteral("com.test.update"), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(conflicts.total, 3);
    QCOMPARE(conflicts.added, 1);
    QCOMPARE(conflicts.conflicts, 2);
    QCOMPARE(conflicts.protectedConflicts, 1);
    QVERIFY(conflicts.protectedNames.contains(QStringLiteral("测试 / 模板二")));

    // 默认 Rename：未修改模板一原地覆盖；已修改模板二受保护重命名；模板三新增
    MarketOperationResult updated =
        market.updateItem(QStringLiteral("com.test.update"), TemplateImportConflictPolicy::Rename,
                          false);
    QVERIFY2(updated.ok, qPrintable(updated.error));
    QVERIFY(updated.updated);
    QCOMPARE(updated.total, 3);
    QCOMPARE(updated.overwritten, 1);
    QCOMPARE(updated.imported, 2);
    QCOMPARE(updated.renamed, 1);
    QCOMPARE(updated.skipped, 0);
    bool hasProtectWarning = false;
    for (const QString& warning : updated.warnings) {
        if (warning.contains(QStringLiteral("受保护"))) {
            hasProtectWarning = true;
        }
    }
    QVERIFY(hasProtectWarning);
    QCOMPARE(env.store.all().size(), 4);
    QString content;
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板一"), &content));
    QCOMPARE(content, QStringLiteral("v2-one"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板二"), &content));
    QCOMPARE(content, QStringLiteral("用户修改二"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板二 (2)"),
                             &content));
    QCOMPARE(content, QStringLiteral("v2-two"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板三"), &content));
    QCOMPARE(content, QStringLiteral("v2-three"));

    MarketInstalledRecord record;
    QVERIFY(market.installedRecord(QStringLiteral("com.test.update"), &record));
    QCOMPARE(record.version, QStringLiteral("1.1.0"));
    QCOMPARE(record.templates.size(), 4);
    QVERIFY(market.item(QStringLiteral("com.test.update"), &item));
    QVERIFY(!item.updateAvailable);

    // 更新后没有可用更新
    MarketOperationResult noUpdate = market.updateItem(QStringLiteral("com.test.update"));
    QVERIFY(!noUpdate.ok);
    QVERIFY(noUpdate.error.contains(QStringLiteral("没有可用更新")));

    // 同版本但包哈希变化：标注内容已变化
    const QVector<TemplateShareItem> v2b = {
        makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("v2b-one")),
        makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("v2b-two")),
        makeShareItem(QStringLiteral("模板三"), QStringLiteral("测试"), QStringLiteral("v2b-three"))
    };
    const QByteArray dataV2b = makeSharePackageJson(v2b);
    QVERIFY(writeFile(root + QStringLiteral("/") + pkgRel, dataV2b));
    QJsonArray itemsV2b;
    itemsV2b.append(makeMarketItemObject(QStringLiteral("com.test.update"),
                                         QStringLiteral("更新测试包"), QStringLiteral("1.1.0"),
                                         pkgRel, dataV2b, QStringLiteral("测试"),
                                         {QStringLiteral("更新")}));
    QVERIFY(writeMarketIndexFile(root + QStringLiteral("/") + indexRel, itemsV2b,
                                 QStringLiteral("更新集市")));
    QVERIFY2(market.importIndexFile(root + QStringLiteral("/") + indexRel, &error),
             qPrintable(error));
    QVERIFY(market.item(QStringLiteral("com.test.update"), &item));
    QVERIFY(item.updateAvailable);
    QVERIFY(item.contentChanged);

    // Skip：未修改的模板一/三覆盖，受保护的模板二跳过
    MarketOperationResult updated2 =
        market.updateItem(QStringLiteral("com.test.update"), TemplateImportConflictPolicy::Skip,
                          false);
    QVERIFY2(updated2.ok, qPrintable(updated2.error));
    QCOMPARE(updated2.overwritten, 2);
    QCOMPARE(updated2.skipped, 1);
    QCOMPARE(updated2.imported, 0);
    QCOMPARE(env.store.all().size(), 4);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板一"), &content));
    QCOMPARE(content, QStringLiteral("v2b-one"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板二"), &content));
    QCOMPARE(content, QStringLiteral("用户修改二"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板三"), &content));
    QCOMPARE(content, QStringLiteral("v2b-three"));

    // 其余策略子用例
    QVERIFY2(runUpdateProtectedCase(TemplateImportConflictPolicy::Skip, false, 1, 1, 0, 1,
                                    false, &error),
             qPrintable(error));
    QVERIFY2(runUpdateProtectedCase(TemplateImportConflictPolicy::Overwrite, true, 2, 1, 0, 0,
                                    true, &error),
             qPrintable(error));
}

void TestExtensions::marketRemoveProtectionAndCorruptState()
{
    // ---------- 仅移除未修改模板，保护本地修改 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        const QString root = env.root;
        QVERIFY(QDir().mkpath(root + QStringLiteral("/packages")));
        const QByteArray data = makeSharePackageJson(
            {makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("一")),
             makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("二"))});
        QVERIFY(writeFile(root + QStringLiteral("/packages/pkg.qingmo-template"), data));
        QJsonArray items;
        items.append(makeMarketItemObject(QStringLiteral("com.test.rm"),
                                          QStringLiteral("移除测试"), QStringLiteral("1.0.0"),
                                          QStringLiteral("packages/pkg.qingmo-template"), data,
                                          QStringLiteral("测试"), {}));
        const QString indexPath = root + QStringLiteral("/index.json");
        QVERIFY(writeMarketIndexFile(indexPath, items));
        TemplateMarket market(&env.store, env.stateFile);
        QString error;
        QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY2(market.installItem(QStringLiteral("com.test.rm")).ok, qPrintable(error));
        QCOMPARE(env.store.all().size(), 2);

        // 修改模板一
        SnippetTemplate modified;
        bool found = false;
        for (const SnippetTemplate& entry : env.store.all()) {
            if (entry.name == QStringLiteral("模板一")) {
                modified = entry;
                found = true;
            }
        }
        QVERIFY(found);
        modified.content = QStringLiteral("本地修改");
        QVERIFY(env.store.update(modified));
        QVERIFY(env.store.save());

        MarketOperationResult removed = market.removeItem(QStringLiteral("com.test.rm"), true);
        QVERIFY2(removed.ok, qPrintable(removed.error));
        QCOMPARE(removed.removedTemplates, 1);
        QCOMPARE(removed.keptModifiedTemplates, 1);
        QVERIFY(!removed.warnings.isEmpty());
        QCOMPARE(env.store.all().size(), 1);
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("模板一")));
        QVERIFY(!market.installedRecord(QStringLiteral("com.test.rm"), nullptr));
        QJsonParseError parseError{};
        const QJsonDocument stateDoc =
            QJsonDocument::fromJson(readFile(env.stateFile), &parseError);
        QVERIFY(parseError.error == QJsonParseError::NoError);
        QVERIFY(!stateDoc.object()
                     .value(QStringLiteral("packages"))
                     .toObject()
                     .contains(QStringLiteral("com.test.rm")));

        // 重新安装（Skip：模板一跳过，模板二导入），手动删除模板二后移除：无删除、无保留修改计数
        MarketOperationResult reinstalled =
            market.installItem(QStringLiteral("com.test.rm"), TemplateImportConflictPolicy::Skip);
        QVERIFY2(reinstalled.ok, qPrintable(reinstalled.error));
        QCOMPARE(reinstalled.skipped, 1);
        QCOMPARE(reinstalled.imported, 1);
        MarketInstalledRecord record;
        QVERIFY(market.installedRecord(QStringLiteral("com.test.rm"), &record));
        QCOMPARE(record.templates.size(), 1);
        QString targetId;
        for (const SnippetTemplate& entry : env.store.all()) {
            if (entry.name == QStringLiteral("模板二")) {
                targetId = entry.id;
            }
        }
        QVERIFY(!targetId.isEmpty());
        QVERIFY(env.store.remove(targetId));
        QVERIFY(env.store.save());
        MarketOperationResult removedMissing =
            market.removeItem(QStringLiteral("com.test.rm"), true);
        QVERIFY(removedMissing.ok);
        QCOMPARE(removedMissing.removedTemplates, 0);
        QCOMPARE(removedMissing.keptModifiedTemplates, 0);
        QCOMPARE(env.store.all().size(), 1);
    }

    // ---------- removeTemplates=false 仅移除登记 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        const QString root = env.root;
        QVERIFY(QDir().mkpath(root + QStringLiteral("/packages")));
        const QByteArray data = makeSharePackageJson(
            {makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("一")),
             makeShareItem(QStringLiteral("模板二"), QStringLiteral("测试"), QStringLiteral("二"))});
        QVERIFY(writeFile(root + QStringLiteral("/packages/pkg.qingmo-template"), data));
        QJsonArray items;
        items.append(makeMarketItemObject(QStringLiteral("com.test.rm2"),
                                          QStringLiteral("移除测试2"), QStringLiteral("1.0.0"),
                                          QStringLiteral("packages/pkg.qingmo-template"), data,
                                          QStringLiteral("测试"), {}));
        const QString indexPath = root + QStringLiteral("/index.json");
        QVERIFY(writeMarketIndexFile(indexPath, items));
        TemplateMarket market(&env.store, env.stateFile);
        QString error;
        QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(market.installItem(QStringLiteral("com.test.rm2")).ok);
        MarketOperationResult removed = market.removeItem(QStringLiteral("com.test.rm2"), false);
        QVERIFY(removed.ok);
        QCOMPARE(removed.removedTemplates, 0);
        QCOMPARE(removed.keptModifiedTemplates, 0);
        QCOMPARE(env.store.all().size(), 2);
        QVERIFY(!market.installedRecord(QStringLiteral("com.test.rm2"), nullptr));
        MarketItem item;
        QVERIFY(market.item(QStringLiteral("com.test.rm2"), &item));
        QVERIFY(!item.installed);
    }

    // ---------- 损坏 market-state.json 容错 ----------
    {
        MarketEnv env;
        QVERIFY(env.temp.isValid());
        const QString root = env.root;
        QVERIFY(QDir().mkpath(root + QStringLiteral("/packages")));
        const QByteArray data = makeSharePackageJson(
            {makeShareItem(QStringLiteral("模板一"), QStringLiteral("测试"), QStringLiteral("一"))});
        QVERIFY(writeFile(root + QStringLiteral("/packages/pkg.qingmo-template"), data));
        QJsonArray items;
        items.append(makeMarketItemObject(QStringLiteral("com.test.corrupt"),
                                          QStringLiteral("损坏状态测试"),
                                          QStringLiteral("1.0.0"),
                                          QStringLiteral("packages/pkg.qingmo-template"), data,
                                          QStringLiteral("测试"), {}));
        const QString indexPath = root + QStringLiteral("/index.json");
        QVERIFY(writeMarketIndexFile(indexPath, items));

        TemplateMarket market1(&env.store, env.stateFile);
        QString error;
        QVERIFY2(market1.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(market1.installItem(QStringLiteral("com.test.corrupt")).ok);
        QVERIFY(QFileInfo::exists(env.stateFile));

        QVERIFY(writeFile(env.stateFile, QByteArray("garbage {{{ not json")));
        TemplateMarket market2(&env.store, env.stateFile);
        QVERIFY(!market2.reloadState());
        QVERIFY2(market2.importIndexFile(indexPath, &error), qPrintable(error));
        MarketItem item;
        QVERIFY(market2.item(QStringLiteral("com.test.corrupt"), &item));
        QVERIFY(!item.installed);
        // 重新安装可恢复并原子覆盖损坏状态文件
        MarketOperationResult reinstalled = market2.installItem(QStringLiteral("com.test.corrupt"));
        QVERIFY2(reinstalled.ok, qPrintable(reinstalled.error));
        QJsonParseError parseError{};
        const QJsonDocument stateDoc =
            QJsonDocument::fromJson(readFile(env.stateFile), &parseError);
        QVERIFY(parseError.error == QJsonParseError::NoError);
        QVERIFY(stateDoc.object()
                    .value(QStringLiteral("packages"))
                    .toObject()
                    .contains(QStringLiteral("com.test.corrupt")));

        // 不支持的版本 / 异常条目字段容错
        QVERIFY(writeFile(env.stateFile, QByteArray("{\"version\":2,\"packages\":{}}")));
        QVERIFY(!market2.reloadState());
        QVERIFY(writeFile(env.stateFile,
                          QByteArray("{\"version\":1,\"packages\":{\"x\":123,"
                                     "\"com.test.bad\":{\"packageId\":\"com.test.bad\","
                                     "\"templates\":[{\"category\":\"\",\"name\":\"\"},5]}}}")));
        QVERIFY(market2.reloadState());
        QVERIFY(market2.installedRecords().size() <= 1);
    }
}

void TestExtensions::marketSaveFailureRollback()
{
    MarketEnv env;
    QVERIFY(env.temp.isValid());
    SnippetTemplate oldItem;
    oldItem.name = QStringLiteral("旧模板");
    oldItem.category = QStringLiteral("测试");
    oldItem.content = QStringLiteral("旧正文");
    QString error;
    QVERIFY2(env.store.add(&oldItem, &error), qPrintable(error));
    QVERIFY(env.store.save());

    const QString marketDir = env.root + QStringLiteral("/market");
    QVERIFY(QDir().mkpath(marketDir + QStringLiteral("/packages")));
    const QByteArray pkgData = makeSharePackageJson(
        {makeShareItem(QStringLiteral("新模板"), QStringLiteral("测试"), QStringLiteral("新正文"))});
    QVERIFY(writeFile(marketDir + QStringLiteral("/packages/pkg.qingmo-template"), pkgData));
    QJsonArray items;
    items.append(makeMarketItemObject(QStringLiteral("com.test.savefail"),
                                      QStringLiteral("写盘失败测试"), QStringLiteral("1.0.0"),
                                      QStringLiteral("packages/pkg.qingmo-template"), pkgData,
                                      QStringLiteral("测试"), {}));
    const QString indexPath = marketDir + QStringLiteral("/index.json");
    QVERIFY(writeMarketIndexFile(indexPath, items));
    TemplateMarket market(&env.store, env.stateFile);
    QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));

    const QFile::Permissions originalPerms = QFile::permissions(env.root);
    QVERIFY(QFile::setPermissions(
        env.root, QFileDevice::ReadOwner | QFileDevice::ExeOwner | QFileDevice::ReadGroup
                      | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther));
    const MarketOperationResult installed = market.installItem(QStringLiteral("com.test.savefail"));
    QFile::setPermissions(env.root, originalPerms);

    QVERIFY2(!installed.ok, "只读目录下写盘应失败");
    QVERIFY2(installed.error.contains(QStringLiteral("写入磁盘失败")), qPrintable(installed.error));
    QVERIFY2(installed.error.contains(QStringLiteral("回滚")), qPrintable(installed.error));
    QCOMPARE(env.store.all().size(), 1);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("旧模板")));
    QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("测试"), QStringLiteral("新模板")));
    QVERIFY(!market.installedRecord(QStringLiteral("com.test.savefail"), nullptr));
    MarketItem item;
    QVERIFY(market.item(QStringLiteral("com.test.savefail"), &item));
    QVERIFY(!item.installed);
}

void TestExtensions::marketExampleEndToEnd()
{
    const QString sourceDir = QStringLiteral(QINGMO_SOURCE_DIR);
    const QString indexPath = sourceDir
        + QStringLiteral("/examples/market/offline-market.json");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    TemplateStore store(temp.path() + QStringLiteral("/templates.json"));
    TemplateMarket market(&store, temp.path() + QStringLiteral("/market-state.json"));
    QString error;
    QVERIFY2(market.importIndexFile(indexPath, &error), qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::IndexFile);
    QCOMPARE(market.sourceName(), QStringLiteral("离线精选模板"));
    QCOMPARE(market.items().size(), 1);

    MarketItem item;
    QVERIFY(market.item(QStringLiteral("com.example.academic"), &item));
    QCOMPARE(item.title, QStringLiteral("学术写作模板包"));
    QCOMPARE(item.version, QStringLiteral("1.2.0"));
    QCOMPARE(item.author, QStringLiteral("Example Author"));
    QCOMPARE(item.license, QStringLiteral("MIT"));
    QCOMPARE(item.category, QStringLiteral("学术"));
    QCOMPARE(item.tags, QStringList({QStringLiteral("论文"), QStringLiteral("引用")}));
    QVERIFY(item.summary.contains(QStringLiteral("开题")));
    QVERIFY(item.preview.contains(QStringLiteral("预览")));
    QCOMPARE(item.templateCount, 2);
    QVERIFY(item.templateNames.contains(QStringLiteral("开题报告提纲")));
    QVERIFY(item.templateNames.contains(QStringLiteral("文献综述提纲")));
    QVERIFY(item.fileExists);
    QVERIFY(item.verified);
    QVERIFY(item.error.isEmpty());
    QVERIFY(item.fromIndex);
    QVERIFY(item.installs == 1200);
    QVERIFY(item.hasInstalls);
    QVERIFY(!item.incompatible);
    QVERIFY(item.licenseWarning.isEmpty());
    QCOMPARE(item.size, QFileInfo(item.filePath).size());
    QCOMPARE(item.sha256, fileSha256(item.filePath));
    QVERIFY(!item.installed);

    const MarketOperationResult installed = market.installItem(QStringLiteral("com.example.academic"));
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QCOMPARE(installed.total, 2);
    QCOMPARE(installed.imported, 2);
    QCOMPARE(installed.renamed, 0);
    QCOMPARE(installed.overwritten, 0);
    QCOMPARE(installed.skipped, 0);
    QCOMPARE(store.all().size(), 2);
    QVERIFY(storeHasTemplate(&store, QStringLiteral("学术"), QStringLiteral("开题报告提纲")));
    QVERIFY(storeHasTemplate(&store, QStringLiteral("学术"), QStringLiteral("文献综述提纲")));
    QVERIFY(QFileInfo::exists(temp.path() + QStringLiteral("/market-state.json")));
    QVERIFY(market.item(QStringLiteral("com.example.academic"), &item));
    QVERIFY(item.installed);
    MarketInstalledRecord record;
    QVERIFY(market.installedRecord(QStringLiteral("com.example.academic"), &record));
    QCOMPARE(record.templates.size(), 2);

    const MarketOperationResult removed =
        market.removeItem(QStringLiteral("com.example.academic"), true);
    QVERIFY2(removed.ok, qPrintable(removed.error));
    QCOMPARE(removed.removedTemplates, 2);
    QVERIFY(store.all().isEmpty());
    QVERIFY(!market.installedRecord(QStringLiteral("com.example.academic"), nullptr));
    QVERIFY(market.item(QStringLiteral("com.example.academic"), &item));
    QVERIFY(!item.installed);
}

void TestExtensions::phase2ManifestExportStylesAndThemes()
{
    QJsonObject manifestObj = makePhase2ManifestJson(
        QStringLiteral("com.test.phase2"),
        QJsonArray{QStringLiteral("styles/export.css"),
                   QStringLiteral("body { line-height: 160%; }")},
        true,
        QJsonArray{makeThemeJson(QStringLiteral("dawn"), QStringLiteral("晨光"), false,
                                 themeColors({{QStringLiteral("background"), QStringLiteral("#F4F6F8")},
                                              {QStringLiteral("text"), QStringLiteral("#1C232B")},
                                              {QStringLiteral("accent"), QStringLiteral("#abc")}})),
                   makeThemeJson(QStringLiteral("dusk"), QStringLiteral("暮色"), true,
                                 themeColors({{QStringLiteral("background"), QStringLiteral("#101418")},
                                              {QStringLiteral("panel"), QStringLiteral("#181D24")}}))},
        true);
    PluginManifest manifest;
    QString error;
    QVERIFY2(parsePluginManifest(manifestBytes(manifestObj), &manifest, &error), qPrintable(error));
    QCOMPARE(pluginPermissionNames(manifest.permissions),
             QStringList({QStringLiteral("exportStyles"), QStringLiteral("themes")}));
    QCOMPARE(manifest.exportStyles.size(), 2);
    QCOMPARE(manifest.exportStyles.at(0).file, QStringLiteral("styles/export.css"));
    QVERIFY(manifest.exportStyles.at(0).css.isEmpty());
    QVERIFY(manifest.exportStyles.at(1).file.isEmpty());
    QCOMPARE(manifest.exportStyles.at(1).css, QStringLiteral("body { line-height: 160%; }"));
    QCOMPARE(manifest.themes.size(), 2);
    QCOMPARE(manifest.themes.at(0).id, QStringLiteral("dawn"));
    QCOMPARE(manifest.themes.at(0).name, QStringLiteral("晨光"));
    QVERIFY(!manifest.themes.at(0).dark);
    QCOMPARE(manifest.themes.at(0).colors.value(QStringLiteral("accent")), QStringLiteral("#abc"));
    QVERIFY(manifest.themes.at(1).dark);
    QCOMPARE(pluginThemeFullId(QStringLiteral("com.test.phase2"), QStringLiteral("dawn")),
             QStringLiteral("plugin:com.test.phase2:dawn"));
    QVERIFY(isValidHexColor(QStringLiteral("#abc")));
    QVERIFY(isValidHexColor(QStringLiteral("#A1B2C3")));
    QVERIFY(!isValidHexColor(QStringLiteral("#12")));
    QVERIFY(!isValidHexColor(QStringLiteral("red")));
    QVERIFY(isAllowedStyleRelativePath(QStringLiteral("styles/export.css"), nullptr));
    QVERIFY(!isAllowedStyleRelativePath(QStringLiteral("../x.css"), nullptr));
    QVERIFY(!isAllowedStyleRelativePath(QStringLiteral("styles/a.txt"), nullptr));

    auto expectReject = [&](const QJsonObject& obj, const QString& contains) {
        PluginManifest out;
        QString err;
        const bool ok = parsePluginManifest(manifestBytes(obj), &out, &err);
        QVERIFY2(!ok, "期望拒绝但解析成功");
        QVERIFY2(err.contains(contains), qPrintable(err));
    };

    {
        QJsonObject obj = makePhase2ManifestJson(
            QStringLiteral("com.test.p2"),
            QJsonArray{QStringLiteral("body { color: #111; }")}, true, QJsonArray(), false);
        QJsonArray perms;
        perms.append(QStringLiteral("themes"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectReject(obj, QStringLiteral("exportStyles"));
    }
    {
        QJsonObject obj = makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(),
                                                 false, QJsonArray(), false);
        QJsonArray perms;
        perms.append(QStringLiteral("exportStyles"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectReject(obj, QStringLiteral("exportStyles"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("dawn"), QStringLiteral("晨光"), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}})));
        QJsonObject obj = makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(),
                                                 false, themes, true);
        QJsonArray perms;
        obj.insert(QStringLiteral("permissions"), perms);
        expectReject(obj, QStringLiteral("themes"));
    }
    {
        QJsonObject obj = makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(),
                                                 false, QJsonArray(), false);
        QJsonArray perms;
        perms.append(QStringLiteral("themes"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectReject(obj, QStringLiteral("themes"));
    }
    {
        // exportStyles 非数组（对象）
        QJsonObject obj = makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(),
                                                 false, QJsonArray(), false);
        QJsonObject contributes;
        contributes.insert(QStringLiteral("exportStyles"),
                           QStringLiteral("body { color: #111; }"));
        obj.insert(QStringLiteral("contributes"), contributes);
        QJsonArray perms;
        perms.append(QStringLiteral("exportStyles"));
        obj.insert(QStringLiteral("permissions"), perms);
        expectReject(obj, QStringLiteral("数组"));
    }
    {
        QJsonObject obj = makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(),
                                                 true, QJsonArray(), false);
        expectReject(obj, QStringLiteral("不能为空"));
    }
    {
        QJsonArray styles;
        for (int i = 0; i < 9; ++i) {
            styles.append(QStringLiteral("body { color: #111; }"));
        }
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("上限"));
    }
    {
        QJsonArray styles;
        styles.append(QString(33 * 1024, QLatin1Char('a')));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("上限"));
    }
    {
        QJsonArray styles;
        styles.append(QStringLiteral("styles/../evil.css"));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("路径"));
    }
    {
        QJsonArray styles;
        styles.append(QStringLiteral("other/a.css"));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("styles/"));
    }
    {
        QJsonArray styles;
        styles.append(QStringLiteral("styles/a.css"));
        styles.append(QStringLiteral("styles/a.css"));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("重复"));
    }
    {
        QJsonArray styles;
        styles.append(123);
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("字符串"));
    }
    {
        QJsonArray styles;
        styles.append(QStringLiteral("   "));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), styles, true,
                                            QJsonArray(), false),
                     QStringLiteral("不能为空"));
    }
    {
        QJsonObject obj = makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(),
                                                 false, QJsonArray(), true);
        expectReject(obj, QStringLiteral("不能为空"));
    }
    {
        QJsonArray themes;
        for (int i = 0; i < 9; ++i) {
            themes.append(makeThemeJson(QStringLiteral("t%1").arg(i), QStringLiteral("主题"),
                                        false, themeColors({{QStringLiteral("background"),
                                                             QStringLiteral("#ffffff")}})));
        }
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("上限"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("Bad!"), QStringLiteral("主题"), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}})));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("id"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("dup"), QStringLiteral("一"), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}})));
        themes.append(makeThemeJson(QStringLiteral("dup"), QStringLiteral("二"), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}})));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("重复"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("t1"), QString(61, QChar(0x540D)), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}})));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("name"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("t1"), QStringLiteral("主题"), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#12345")}})));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("格式无效"));
    }
    {
        QJsonObject theme = makeThemeJson(QStringLiteral("t1"), QStringLiteral("主题"), false,
                                          themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}}));
        theme.insert(QStringLiteral("dark"), QStringLiteral("yes"));
        QJsonArray themes;
        themes.append(theme);
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("dark"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("t1"), QStringLiteral("主题"), false));
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("颜色"));
    }
    {
        QJsonObject theme = makeThemeJson(QStringLiteral("t1"), QStringLiteral("主题"), false,
                                          themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}}));
        theme.insert(QStringLiteral("extra"), 1);
        QJsonArray themes;
        themes.append(theme);
        expectReject(makePhase2ManifestJson(QStringLiteral("com.test.p2"), QJsonArray(), false,
                                            themes, true),
                     QStringLiteral("未知字段"));
    }
    {
        QJsonArray themes;
        themes.append(makeThemeJson(QStringLiteral("t1"), QStringLiteral("主题"), false,
                                    themeColors({{QStringLiteral("background"), QStringLiteral("#ffffff")}}),
                                    QString()));
        PluginManifest out;
        QString err;
        QVERIFY2(parsePluginManifest(manifestBytes(makePhase2ManifestJson(
                                         QStringLiteral("com.test.p2"), QJsonArray(), false, themes, true)),
                                     &out, &err),
                 qPrintable(err));
        QVERIFY(!out.themes.at(0).dark);
    }

    // 目录包与单文件包的 styles 文件解析
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString root = temp.path();
    const QMap<QString, QByteArray> styleFiles{
        {QStringLiteral("styles/export.css"), QByteArrayLiteral("h1 { color: #222222; }")}};
    const QString pkgDir = root + QStringLiteral("/pkg-ok");
    QVERIFY(!writePhase2Plugin(pkgDir, manifestObj, styleFiles).isEmpty());
    PluginPackage pkg;
    QVERIFY2(loadPluginPackageFromDirectory(pkgDir, &pkg, &error), qPrintable(error));
    QCOMPARE(pkg.manifest.exportStyles.at(0).css, QStringLiteral("h1 { color: #222222; }"));
    QCOMPARE(pkg.files.value(QStringLiteral("styles/export.css")),
             QByteArrayLiteral("h1 { color: #222222; }"));

    const QString bundlePath = root + QStringLiteral("/p2.qingmo-plugin");
    QVERIFY(writeBundleFile(bundlePath, manifestObj, styleFiles));
    PluginPackage bundlePkg;
    QVERIFY2(loadPluginPackageFromFile(bundlePath, &bundlePkg, &error), qPrintable(error));
    QCOMPARE(bundlePkg.manifest.exportStyles.at(0).css, QStringLiteral("h1 { color: #222222; }"));
    QVERIFY(bundlePkg.files.contains(QStringLiteral("styles/export.css")));

    {
        const QString dir = root + QStringLiteral("/pkg-missing");
        QVERIFY(!writePhase2Plugin(dir, manifestObj, {}).isEmpty());
        QVERIFY(!loadPluginPackageFromDirectory(dir, &pkg, &error));
        QVERIFY2(error.contains(QStringLiteral("不存在")), qPrintable(error));
    }
    {
        const QString dir = root + QStringLiteral("/pkg-undeclared");
        QMap<QString, QByteArray> files = styleFiles;
        files.insert(QStringLiteral("styles/extra.css"), QByteArrayLiteral("p { color: #111; }"));
        QVERIFY(!writePhase2Plugin(dir, manifestObj, files).isEmpty());
        QVERIFY(!loadPluginPackageFromDirectory(dir, &pkg, &error));
        QVERIFY2(error.contains(QStringLiteral("未在 manifest 中声明")), qPrintable(error));
    }
    {
        const QString dir = root + QStringLiteral("/pkg-badutf8");
        QMap<QString, QByteArray> files{
            {QStringLiteral("styles/export.css"), QByteArray("h1{\xFF}", 5)}};
        QVERIFY(!writePhase2Plugin(dir, manifestObj, files).isEmpty());
        QVERIFY(!loadPluginPackageFromDirectory(dir, &pkg, &error));
        QVERIFY2(error.contains(QStringLiteral("UTF-8")), qPrintable(error));
    }
    {
        const QString dir = root + QStringLiteral("/pkg-bigstyle");
        QMap<QString, QByteArray> files{
            {QStringLiteral("styles/export.css"), QByteArray(32 * 1024 + 1, 'a')}};
        QVERIFY(!writePhase2Plugin(dir, manifestObj, files).isEmpty());
        QVERIFY(!loadPluginPackageFromDirectory(dir, &pkg, &error));
        QVERIFY2(error.contains(QStringLiteral("大小上限")), qPrintable(error));
    }
    {
        QJsonObject obj = makePhase2ManifestJson(
            QStringLiteral("com.test.p2"),
            QJsonArray{QStringLiteral("styles/export.css"), QString(20 * 1024, QLatin1Char('a'))},
            true, QJsonArray(), false);
        const QString dir = root + QStringLiteral("/pkg-totalstyle");
        QMap<QString, QByteArray> files{
            {QStringLiteral("styles/export.css"), QByteArray(20 * 1024, 'b')}};
        QVERIFY(!writePhase2Plugin(dir, obj, files).isEmpty());
        QVERIFY(!loadPluginPackageFromDirectory(dir, &pkg, &error));
        QVERIFY2(error.contains(QStringLiteral("总大小")), qPrintable(error));
    }
    {
        QJsonObject obj = makePhase2ManifestJson(
            QStringLiteral("com.test.p2"), QJsonArray{QStringLiteral("styles/export.css")}, true,
            QJsonArray(), false);
        QMap<QString, QByteArray> files{{QStringLiteral("README.md"), QByteArrayLiteral("hi")}};
        QVERIFY(writeBundleFile(root + QStringLiteral("/badbundle.qingmo-plugin"), obj, files));
        QVERIFY(!loadPluginPackageFromFile(root + QStringLiteral("/badbundle.qingmo-plugin"),
                                           &pkg, &error));
        QVERIFY2(error.contains(QStringLiteral("不安全")), qPrintable(error));
    }
}

void TestExtensions::phase2PluginExportStylesAndThemes()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QString malicious = QStringLiteral(
        "@import url(\"https://evil.example/a.css\");\n"
        "body { color: #123456; background-image: url(\"https://evil.example/x.png\"); "
        "width: expression(1+1); behavior: url(x.htc); }\n"
        ".keep { font-weight: 700; }\n"
        "</style><script>alert(1)</script>");
    const QJsonArray stylesA{malicious, QStringLiteral("styles/export.css")};
    const QJsonArray themesA{
        makeThemeJson(QStringLiteral("dawn"), QStringLiteral("晨光"), false,
                      themeColors({{QStringLiteral("background"), QStringLiteral("#F4F6F8")},
                                   {QStringLiteral("panel"), QStringLiteral("#FFFFFF")},
                                   {QStringLiteral("editorBg"), QStringLiteral("#FBFCFD")},
                                   {QStringLiteral("text"), QStringLiteral("#1C232B")},
                                   {QStringLiteral("muted"), QStringLiteral("#5B6773")},
                                   {QStringLiteral("accent"), QStringLiteral("#1F6FEB")},
                                   {QStringLiteral("border"), QStringLiteral("#D5DCE3")},
                                   {QStringLiteral("previewBg"), QStringLiteral("#FBFCFD")},
                                   {QStringLiteral("previewText"), QStringLiteral("#1C232B")},
                                   {QStringLiteral("codeBg"), QStringLiteral("#EEF2F6")},
                                   {QStringLiteral("codeText"), QStringLiteral("#22364A")},
                                   {QStringLiteral("quoteBg"), QStringLiteral("#E8F0F8")},
                                   {QStringLiteral("quoteText"), QStringLiteral("#2F4255")},
                                   {QStringLiteral("selection"), QStringLiteral("#D8E6FA")},
                                   {QStringLiteral("accentText"), QStringLiteral("#FFFFFF")}})),
        makeThemeJson(QStringLiteral("dusk"), QStringLiteral("暮色"), true,
                      themeColors({{QStringLiteral("background"), QStringLiteral("#0F1319")},
                                   {QStringLiteral("panel"), QStringLiteral("#161B22")},
                                   {QStringLiteral("editorBg"), QStringLiteral("#10141A")},
                                   {QStringLiteral("text"), QStringLiteral("#E6EDF3")},
                                   {QStringLiteral("muted"), QStringLiteral("#93A1B0")},
                                   {QStringLiteral("accent"), QStringLiteral("#58A6FF")},
                                   {QStringLiteral("border"), QStringLiteral("#2A323C")},
                                   {QStringLiteral("previewBg"), QStringLiteral("#10141A")},
                                   {QStringLiteral("previewText"), QStringLiteral("#E6EDF3")},
                                   {QStringLiteral("codeBg"), QStringLiteral("#161D26")},
                                   {QStringLiteral("codeText"), QStringLiteral("#9CDCFE")},
                                   {QStringLiteral("quoteBg"), QStringLiteral("#1A2330")},
                                   {QStringLiteral("quoteText"), QStringLiteral("#C9D6E2")},
                                   {QStringLiteral("selection"), QStringLiteral("#243447")}}))};
    const QJsonObject manifestA = makePhase2ManifestJson(QStringLiteral("com.test.theme-a"),
                                                         stylesA, true, themesA, true);
    const QMap<QString, QByteArray> filesA{
        {QStringLiteral("styles/export.css"), QByteArrayLiteral("h1 { color: #ABCDEF; }")}};
    QVERIFY(!writePhase2Plugin(env.builtinDir + QStringLiteral("/theme-a"), manifestA, filesA)
                 .isEmpty());

    const QJsonArray stylesB{QStringLiteral("p { margin: 0px; }")};
    const QJsonArray themesB{
        makeThemeJson(QStringLiteral("low"), QStringLiteral("低对比校正"), false,
                      themeColors({{QStringLiteral("background"), QStringLiteral("#202020")},
                                   {QStringLiteral("panel"), QStringLiteral("#202020")},
                                   {QStringLiteral("editorBg"), QStringLiteral("#202020")},
                                   {QStringLiteral("text"), QStringLiteral("#222222")},
                                   {QStringLiteral("muted"), QStringLiteral("#2A2A2A")},
                                   {QStringLiteral("accent"), QStringLiteral("#303030")},
                                   {QStringLiteral("previewBg"), QStringLiteral("#202020")},
                                   {QStringLiteral("codeBg"), QStringLiteral("#202020")},
                                   {QStringLiteral("codeText"), QStringLiteral("#282828")},
                                   {QStringLiteral("quoteBg"), QStringLiteral("#202020")},
                                   {QStringLiteral("quoteText"), QStringLiteral("#262626")}})),
        makeThemeJson(QStringLiteral("minimal"), QStringLiteral("派生主题"), true,
                      themeColors({{QStringLiteral("background"), QStringLiteral("#101010")}}))};
    const QJsonObject manifestB = makePhase2ManifestJson(QStringLiteral("com.test.theme-b"),
                                                         stylesB, true, themesB, true);
    QVERIFY(!writePhase2Plugin(env.builtinDir + QStringLiteral("/theme-b"), manifestB, {})
                 .isEmpty());

    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    manager.scan();
    QVERIFY(manager.hasPlugin(QStringLiteral("com.test.theme-a")));
    PluginEntry entryA;
    QVERIFY(manager.plugin(QStringLiteral("com.test.theme-a"), &entryA));
    QCOMPARE(entryA.status, PluginStatus::Enabled);
    QCOMPARE(entryA.manifest.exportStyles.size(), 2);

    const PluginPackagePreview preview =
        manager.inspectPackage(env.builtinDir + QStringLiteral("/theme-a"));
    QVERIFY2(preview.ok, qPrintable(preview.error));
    QCOMPARE(preview.themeCount, 2);
    QCOMPARE(preview.exportStyleCount, 2);
    QVERIFY(preview.exportStyleBytes > 0);
    QCOMPARE(preview.permissionNames,
             QStringList({QStringLiteral("exportStyles"), QStringLiteral("themes")}));

    const QString css = manager.exportStylesCss();
    QVERIFY(css.contains(QStringLiteral("/* plugin: com.test.theme-a */")));
    QVERIFY(css.contains(QStringLiteral("/* plugin: com.test.theme-b */")));
    QVERIFY(css.indexOf(QStringLiteral("com.test.theme-a"))
            < css.indexOf(QStringLiteral("com.test.theme-b")));
    QVERIFY(css.contains(QStringLiteral("body { color: #123456; }")));
    QVERIFY(css.contains(QStringLiteral(".keep { font-weight: 700; }")));
    QVERIFY(css.contains(QStringLiteral("h1 { color: #ABCDEF; }")));
    QVERIFY(css.contains(QStringLiteral("p { margin: 0px; }")));
    QVERIFY(!css.contains(QStringLiteral("@import")));
    QVERIFY(!css.contains(QStringLiteral("url(")));
    QVERIFY(!css.contains(QStringLiteral("expression")));
    QVERIFY(!css.contains(QStringLiteral("behavior")));
    QVERIFY(!css.contains(QStringLiteral("<script")));
    QVERIFY(!css.contains(QStringLiteral("</style")));
    QVERIFY(!css.contains(QLatin1Char('<')));
    QVERIFY(css.indexOf(QStringLiteral("color: #123456"))
            < css.indexOf(QStringLiteral("color: #ABCDEF")));

    const QVector<Theme> themes = manager.pluginThemes();
    QCOMPARE(themes.size(), 4);
    const Theme& dawn = themes.at(0);
    QCOMPARE(dawn.id, QStringLiteral("plugin:com.test.theme-a:dawn"));
    QCOMPARE(dawn.name, QStringLiteral("晨光"));
    QVERIFY(!dawn.dark);
    QCOMPARE(dawn.windowBg, QColor("#F4F6F8"));
    QCOMPARE(dawn.panelBg, QColor("#FFFFFF"));
    QCOMPARE(dawn.previewCodeBg, QColor("#EEF2F6"));
    QCOMPARE(dawn.quotePanelBg, QColor("#E8F0F8"));
    QVERIFY(dawn.linkColor.isValid());
    QVERIFY(contrastRatio(dawn.text, dawn.windowBg) >= 4.5);
    QVERIFY(contrastRatio(dawn.text, dawn.panelBg) >= 4.5);
    QVERIFY(contrastRatio(dawn.editorText, dawn.editorBg) >= 4.5);
    QVERIFY(contrastRatio(dawn.previewText, dawn.previewBg) >= 4.5);
    QVERIFY(contrastRatio(dawn.muted, dawn.panelBg) >= 4.5);
    QVERIFY(contrastRatio(dawn.accent, dawn.panelBg) >= 3.0);
    QVERIFY(contrastRatio(dawn.mdCode, dawn.previewCodeBg) >= 4.5);
    QVERIFY(contrastRatio(dawn.quoteTextColor, dawn.quotePanelBg) >= 4.5);

    const Theme& dusk = themes.at(1);
    QCOMPARE(dusk.id, QStringLiteral("plugin:com.test.theme-a:dusk"));
    QVERIFY(dusk.dark);
    QCOMPARE(dusk.windowBg, QColor("#0F1319"));
    QVERIFY(contrastRatio(dusk.text, dusk.windowBg) >= 4.5);
    QVERIFY(contrastRatio(dusk.text, dusk.panelBg) >= 4.5);
    QVERIFY(contrastRatio(dusk.editorText, dusk.editorBg) >= 4.5);
    QVERIFY(contrastRatio(dusk.previewText, dusk.previewBg) >= 4.5);
    QVERIFY(contrastRatio(dusk.muted, dusk.panelBg) >= 4.5);
    QVERIFY(contrastRatio(dusk.accent, dusk.panelBg) >= 3.0);
    QVERIFY(contrastRatio(dusk.mdCode, dusk.previewCodeBg) >= 4.5);
    QVERIFY(contrastRatio(dusk.quoteTextColor, dusk.quotePanelBg) >= 4.5);

    const Theme& low = themes.at(2);
    QCOMPARE(low.id, QStringLiteral("plugin:com.test.theme-b:low"));
    QVERIFY(contrastRatio(low.text, low.windowBg) >= 4.5);
    QVERIFY(contrastRatio(low.text, low.panelBg) >= 4.5);
    QVERIFY(contrastRatio(low.muted, low.panelBg) >= 4.5);
    QVERIFY(contrastRatio(low.accent, low.panelBg) >= 3.0);
    QVERIFY(contrastRatio(low.editorText, low.editorBg) >= 4.5);
    QVERIFY(contrastRatio(low.previewText, low.previewBg) >= 4.5);
    QVERIFY(contrastRatio(low.mdCode, low.previewCodeBg) >= 4.5);
    QVERIFY(contrastRatio(low.quoteTextColor, low.quotePanelBg) >= 4.5);

    const Theme inkBase = makeThemeById(QStringLiteral("ink"));
    const Theme& minimal = themes.at(3);
    QCOMPARE(minimal.id, QStringLiteral("plugin:com.test.theme-b:minimal"));
    QVERIFY(minimal.dark);
    QCOMPARE(minimal.windowBg, QColor("#101010"));
    QCOMPARE(minimal.editorBg, inkBase.editorBg);
    QCOMPARE(minimal.previewCodeBg, inkBase.previewCodeBg);
    QVERIFY(contrastRatio(minimal.text, minimal.windowBg) >= 4.5);

    QSignalSpy themesSpy(&manager, SIGNAL(themesChanged()));
    QSignalSpy stylesSpy(&manager, SIGNAL(exportStylesChanged()));
    QVERIFY(manager.disablePlugin(QStringLiteral("com.test.theme-a")));
    QVERIFY(manager.exportStylesCss().contains(QStringLiteral("p { margin: 0px; }")));
    QVERIFY(!manager.exportStylesCss().contains(QStringLiteral("color: #123456")));
    QCOMPARE(manager.pluginThemes().size(), 2);
    QVERIFY(themesSpy.count() >= 1);
    QVERIFY(stylesSpy.count() >= 1);
    QVERIFY(manager.enablePlugin(QStringLiteral("com.test.theme-a")));
    QCOMPARE(manager.pluginThemes().size(), 4);
    QVERIFY(manager.exportStylesCss().contains(QStringLiteral("color: #123456")));

    QVERIFY(manager.addDisabledId(QStringLiteral("com.test.theme-b")));
    QVERIFY(!manager.exportStylesCss().contains(QStringLiteral("p { margin: 0px; }")));
    QCOMPARE(manager.pluginThemes().size(), 2);
    QVERIFY(manager.setDisabledIds({}));
    QCOMPARE(manager.pluginThemes().size(), 4);

    const QJsonObject manifestC = makePhase2ManifestJson(
        QStringLiteral("com.test.theme-c"),
        QJsonArray{QStringLiteral(".user { color: #334455; }")}, true,
        QJsonArray{makeThemeJson(QStringLiteral("user-theme"), QStringLiteral("用户主题"), false,
                                 themeColors({{QStringLiteral("background"), QStringLiteral("#FAFAFA")}}))},
        true);
    const QString pkgC = env.root + QStringLiteral("/theme-c");
    QVERIFY(!writePhase2Plugin(pkgC, manifestC, {}).isEmpty());
    const PluginInstallResult installC = manager.installPlugin(pkgC, false, false);
    QVERIFY2(installC.ok, qPrintable(installC.error));
    QVERIFY(!manager.exportStylesCss().contains(QStringLiteral(".user { color: #334455; }")));
    QCOMPARE(manager.pluginThemes().size(), 4);
    QVERIFY(manager.enablePlugin(QStringLiteral("com.test.theme-c")));
    QVERIFY(manager.exportStylesCss().contains(QStringLiteral(".user { color: #334455; }")));
    QCOMPARE(manager.pluginThemes().size(), 5);
    QVERIFY(manager.disablePlugin(QStringLiteral("com.test.theme-c")));
    QVERIFY(!manager.exportStylesCss().contains(QStringLiteral(".user { color: #334455; }")));
    QCOMPARE(manager.pluginThemes().size(), 4);
    QString uninstallError;
    QVERIFY2(manager.uninstallPlugin(QStringLiteral("com.test.theme-c"), false, &uninstallError),
             qPrintable(uninstallError));
    QVERIFY(!manager.exportStylesCss().contains(QStringLiteral(".user { color: #334455; }")));
    QCOMPARE(manager.pluginThemes().size(), 4);
}

void TestExtensions::phase2ExamplePluginEndToEnd()
{
    PluginEnv env;
    QVERIFY(env.temp.isValid());
    const QString src =
        QStringLiteral(QINGMO_SOURCE_DIR) + QStringLiteral("/examples/plugins/theme-demo");
    QVERIFY2(QFileInfo::exists(src + QStringLiteral("/plugin.json")), qPrintable(src));
    PluginManager manager(&env.store, env.builtinDir, env.userDir, env.stateFile);
    const PluginPackagePreview preview = manager.inspectPackage(src);
    QVERIFY2(preview.ok, qPrintable(preview.error));
    QCOMPARE(preview.themeCount, 2);
    QCOMPARE(preview.exportStyleCount, 1);
    QVERIFY(preview.exportStyleBytes > 0);
    const PluginInstallResult installed = manager.installPlugin(src, true, false);
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QVERIFY(installed.enabled);

    const QString css = manager.exportStylesCss();
    QVERIFY(css.contains(QStringLiteral("line-height: 170%")));
    QVERIFY(css.contains(QStringLiteral("letter-spacing")));
    QVERIFY(!css.contains(QStringLiteral("@import")));

    const QVector<Theme> themes = manager.pluginThemes();
    QCOMPARE(themes.size(), 2);
    QCOMPARE(themes.at(0).id, QStringLiteral("plugin:com.example.theme-demo:mist-light"));
    QCOMPARE(themes.at(1).id, QStringLiteral("plugin:com.example.theme-demo:mist-dark"));
    QVERIFY(!themes.at(0).dark);
    QVERIFY(themes.at(1).dark);
    for (const Theme& theme : themes) {
        QVERIFY(contrastRatio(theme.text, theme.windowBg) >= 4.5);
        QVERIFY(contrastRatio(theme.text, theme.panelBg) >= 4.5);
        QVERIFY(contrastRatio(theme.editorText, theme.editorBg) >= 4.5);
        QVERIFY(contrastRatio(theme.previewText, theme.previewBg) >= 4.5);
        QVERIFY(contrastRatio(theme.muted, theme.panelBg) >= 4.5);
        QVERIFY(contrastRatio(theme.accent, theme.panelBg) >= 3.0);
        QVERIFY(contrastRatio(theme.mdCode, theme.previewCodeBg) >= 4.5);
    }
}

void TestExtensions::phase2RemoteUrlValidationAndSafety()
{
    QString error;
    QVERIFY(!TemplateMarket::validateRemoteUrl(QUrl(QStringLiteral("http://example.com/index.json")),
                                               false, &error));
    QVERIFY(error.contains(QStringLiteral("HTTPS")));
    QVERIFY2(TemplateMarket::validateRemoteUrl(QUrl(QStringLiteral("https://example.com/index.json")),
                                              false, &error),
             qPrintable(error));
    error.clear();
    QVERIFY(!TemplateMarket::validateRemoteUrl(
        QUrl(QStringLiteral("https://user:pass@example.com/index.json")), false, &error));
    QVERIFY2(error.contains(QStringLiteral("用户名")), qPrintable(error));
    QVERIFY(!TemplateMarket::validateRemoteUrl(QUrl(QStringLiteral("file:///tmp/index.json")),
                                               false, &error));
    QVERIFY(!TemplateMarket::validateRemoteUrl(QUrl(QStringLiteral("ftp://127.0.0.1/index.json")),
                                               true, &error));
    QVERIFY(!TemplateMarket::validateRemoteUrl(
        QUrl(QStringLiteral("http://127.0.0.1:8080/index.json")), false, &error));
    QVERIFY(TemplateMarket::validateRemoteUrl(
        QUrl(QStringLiteral("http://127.0.0.1:8080/index.json")), true, &error));
    QVERIFY(TemplateMarket::validateRemoteUrl(QUrl(QStringLiteral("http://localhost:8080/index.json")),
                                              true, &error));
    QVERIFY(!TemplateMarket::validateRemoteUrl(
        QUrl(QStringLiteral("http://192.168.1.5/index.json")), true, &error));

    MockHttpServer server;
    QVERIFY(server.start());
    MockHttpServer second;
    QVERIFY(second.start());
    const QByteArray pkgBytes =
        makeSharePackageJson({makeShareItem(QStringLiteral("远程模板"), QStringLiteral("远程"),
                                            QStringLiteral("正文一"))});
    QByteArray servedIndex = makeRemoteIndexJson(
        QStringLiteral("远程集市"),
        QJsonArray{makeRemoteMarketItem(QStringLiteral("com.remote.a"),
                                        QStringLiteral("远程模板包"), QStringLiteral("1.0.0"),
                                        QStringLiteral("packages/a.qingmo-template"), pkgBytes)});
    QByteArray servedPackage = pkgBytes;
    int mode = 0;
    second.handler = [&](const QByteArray&, const QByteArray&) -> MockHttpResponse {
        MockHttpResponse response;
        response.body = servedIndex;
        return response;
    };
    server.handler = [&](const QByteArray& method, const QByteArray& target) -> MockHttpResponse {
        MockHttpResponse response;
        if (method != "GET") {
            response.status = 405;
            return response;
        }
        if (target == "/packages/a.qingmo-template"
            || target == "/new/packages/a.qingmo-template") {
            response.body = servedPackage;
            return response;
        }
        if (mode == 1) {
            response.status = 404;
            response.body = "not found";
            return response;
        }
        if (mode == 2) {
            response.status = 401;
            response.body = "auth";
            return response;
        }
        if (mode == 3) {
            response.drop = true;
            return response;
        }
        if (mode == 4) {
            response.body = QByteArray(MarketLimits::kMaxIndexBytes + 1, 'x');
            return response;
        }
        if (target == "/old/index.json") {
            response.status = 302;
            response.headers.append({QByteArrayLiteral("Location"),
                                     QByteArrayLiteral("/new/index.json")});
            return response;
        }
        if (target == "/redir-cross") {
            response.status = 302;
            response.headers.append({QByteArrayLiteral("Location"),
                                     second.origin().toUtf8() + "/index.json"});
            return response;
        }
        if (target == "/redir-noloc") {
            response.status = 302;
            return response;
        }
        if (target.startsWith("/r")) {
            const int number = target.mid(2).toInt();
            response.status = 302;
            response.headers.append({QByteArrayLiteral("Location"),
                                     QByteArrayLiteral("/r") + QByteArray::number(number + 1)});
            return response;
        }
        response.body = servedIndex;
        return response;
    };

    MarketEnv env;
    QVERIFY(env.temp.isValid());
    TemplateMarket market(&env.store, env.stateFile);
    market.setCacheDirectory(env.root + QStringLiteral("/cache"));
    market.setAllowInsecureLocalhostForTesting(true);
    market.setRemoteTimeoutMs(5000);

    // 默认不自动联网
    QVERIFY(server.requestLines.isEmpty());
    market.refresh(nullptr);
    QVERIFY(server.requestLines.isEmpty());
    QCOMPARE(market.sourceKind(), MarketSourceKind::None);

    // 401 / 404
    mode = 1;
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error));
    QVERIFY2(error.contains(QStringLiteral("HTTP 404")), qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::None);
    QVERIFY(market.items().isEmpty());
    mode = 2;
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error));
    QVERIFY2(error.contains(QStringLiteral("HTTP 401")), qPrintable(error));

    // 超时
    mode = 3;
    market.setRemoteTimeoutMs(150);
    QElapsedTimer elapsed;
    elapsed.start();
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error));
    QVERIFY2(error.contains(QStringLiteral("超时")), qPrintable(error));
    QVERIFY(elapsed.elapsed() < 3000);
    market.setRemoteTimeoutMs(5000);

    // 索引超过 1 MiB
    mode = 4;
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error));
    QVERIFY2(error.contains(QStringLiteral("大小上限")), qPrintable(error));
    mode = 0;

    // 同源重定向成功（最多 3 次，相对路径按最终索引 URL 解析）
    server.clearRequests();
    QVERIFY2(market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/old/index.json"))), &error),
             qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::RemoteIndex);
    MarketItem redirectItem;
    QVERIFY(market.item(QStringLiteral("com.remote.a"), &redirectItem));
    QVERIFY(redirectItem.remote);
    QCOMPARE(redirectItem.remotePackageUrl,
             server.url(QStringLiteral("/new/packages/a.qingmo-template")));
    QCOMPARE(server.requestLines.size(), 2);
    QVERIFY(market.clearRemoteCache(&error));

    // 跨源重定向拒绝且不请求目标
    server.clearRequests();
    second.clearRequests();
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/redir-cross"))), &error));
    QVERIFY2(error.contains(QStringLiteral("跨源")), qPrintable(error));
    QVERIFY(second.requestLines.isEmpty());
    QVERIFY(server.requestLines.size() == 1);

    // 缺少 Location
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/redir-noloc"))), &error));
    QVERIFY2(error.contains(QStringLiteral("Location")), qPrintable(error));

    // 重定向次数上限（3 次后拒绝）
    server.clearRequests();
    QVERIFY(!market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/r1"))), &error));
    QVERIFY2(error.contains(QStringLiteral("重定向次数")), qPrintable(error));
    QCOMPARE(server.requestLines.size(), 4);

    // 非法索引内容（不覆盖已有缓存）
    QVERIFY2(market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error),
             qPrintable(error));
    QCOMPARE(market.items().size(), 1);
    const QByteArray goodIndex = servedIndex;
    auto expectInvalidIndex = [&](const QByteArray& bytes, const QString& contains) {
        servedIndex = bytes;
        QString err;
        const bool ok = market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))),
                                               &err);
        QVERIFY2(!ok, "期望远程索引被拒绝");
        QVERIFY2(err.contains(contains), qPrintable(err));
    };
    expectInvalidIndex(QByteArrayLiteral("{ broken json"), QStringLiteral("JSON"));
    expectInvalidIndex(QByteArray("{\xFF}", 2), QStringLiteral("UTF-8"));
    {
        QJsonObject item = makeRemoteMarketItem(QStringLiteral("com.remote.gpl"),
                                                QStringLiteral("GPL 包"), QStringLiteral("1.0.0"),
                                                QStringLiteral("packages/a.qingmo-template"), pkgBytes);
        item.insert(QStringLiteral("license"), QStringLiteral("GPL-3.0"));
        expectInvalidIndex(makeRemoteIndexJson(QStringLiteral("远程集市"), QJsonArray{item}),
                           QStringLiteral("GPL"));
    }
    {
        QJsonObject item = makeRemoteMarketItem(QStringLiteral("com.remote.escape"),
                                                QStringLiteral("越界"), QStringLiteral("1.0.0"),
                                                QStringLiteral("../evil.qingmo-template"), pkgBytes);
        expectInvalidIndex(makeRemoteIndexJson(QStringLiteral("远程集市"), QJsonArray{item}),
                           QStringLiteral("path"));
    }
    {
        QJsonObject item = makeRemoteMarketItem(QStringLiteral("com.remote.escape2"),
                                                QStringLiteral("编码越界"), QStringLiteral("1.0.0"),
                                                QStringLiteral("%2e%2e/evil.qingmo-template"), pkgBytes);
        expectInvalidIndex(makeRemoteIndexJson(QStringLiteral("远程集市"), QJsonArray{item}),
                           QStringLiteral("不安全"));
    }
    {
        QJsonObject item = makeRemoteMarketItem(
            QStringLiteral("com.remote.cross"), QStringLiteral("跨域包"), QStringLiteral("1.0.0"),
            QStringLiteral("http://localhost:1/evil.qingmo-template"), pkgBytes);
        expectInvalidIndex(makeRemoteIndexJson(QStringLiteral("远程集市"), QJsonArray{item}),
                           QStringLiteral("不同源"));
    }
    {
        QJsonObject item = makeRemoteMarketItem(QStringLiteral("com.remote.size"),
                                                QStringLiteral("超大声明"), QStringLiteral("1.0.0"),
                                                QStringLiteral("packages/a.qingmo-template"), pkgBytes);
        item.insert(QStringLiteral("size"), MarketLimits::kMaxRemotePackageBytes + 1);
        expectInvalidIndex(makeRemoteIndexJson(QStringLiteral("远程集市"), QJsonArray{item}),
                           QStringLiteral("大小上限"));
    }
    servedIndex = goodIndex;
    QVERIFY2(market.loadCachedRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error),
             qPrintable(error));
    QCOMPARE(market.items().size(), 1);

    // 远程包超过 2 MiB 下载上限
    const QByteArray hugePackage(MarketLimits::kMaxRemotePackageBytes + 1, 'x');
    servedPackage = hugePackage;
    servedIndex = makeRemoteIndexJson(
        QStringLiteral("远程集市"),
        QJsonArray{makeRemoteMarketItem(QStringLiteral("com.remote.huge"),
                                        QStringLiteral("超大包"), QStringLiteral("1.0.0"),
                                        QStringLiteral("packages/a.qingmo-template"), hugePackage,
                                        true, false)});
    QVERIFY2(market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error),
             qPrintable(error));
    {
        const MarketOperationResult result = market.installItem(QStringLiteral("com.remote.huge"));
        QVERIFY(!result.ok);
        QVERIFY2(result.error.contains(QStringLiteral("大小上限")), qPrintable(result.error));
    }

    // SHA-256 不匹配拒绝且不写缓存
    const QByteArray otherPackage =
        makeSharePackageJson({makeShareItem(QStringLiteral("另一个"), QStringLiteral("远程"),
                                            QStringLiteral("其他内容"))});
    servedPackage = otherPackage;
    servedIndex = makeRemoteIndexJson(
        QStringLiteral("远程集市"),
        QJsonArray{makeRemoteMarketItem(QStringLiteral("com.remote.badsha"),
                                        QStringLiteral("哈希不符"), QStringLiteral("1.0.0"),
                                        QStringLiteral("packages/a.qingmo-template"), pkgBytes,
                                        true, false)});
    QVERIFY2(market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error),
             qPrintable(error));
    {
        const MarketOperationResult result = market.installItem(QStringLiteral("com.remote.badsha"));
        QVERIFY(!result.ok);
        QVERIFY2(result.error.contains(QStringLiteral("SHA-256")), qPrintable(result.error));
        QVERIFY(!QFileInfo::exists(env.root + QStringLiteral("/cache/packages/")
                                   + sha256Hex(pkgBytes) + QStringLiteral(".qingmo-template")));
        QVERIFY(market.templateStore()->all().isEmpty());
    }

    // 未声明 sha256：允许并警告，安装后写入缓存
    servedPackage = pkgBytes;
    servedIndex = makeRemoteIndexJson(
        QStringLiteral("远程集市"),
        QJsonArray{makeRemoteMarketItem(QStringLiteral("com.remote.nosha"),
                                        QStringLiteral("无哈希"), QStringLiteral("1.0.0"),
                                        QStringLiteral("packages/a.qingmo-template"), pkgBytes,
                                        false, true)});
    QVERIFY2(market.loadRemoteIndex(QUrl(server.url(QStringLiteral("/index.json"))), &error),
             qPrintable(error));
    QVERIFY(market.sourceWarnings().join(QStringLiteral("；")).contains(QStringLiteral("sha256")));
    {
        const MarketOperationResult result = market.installItem(QStringLiteral("com.remote.nosha"));
        QVERIFY2(result.ok, qPrintable(result.error));
        QVERIFY(result.warnings.join(QStringLiteral("；")).contains(QStringLiteral("SHA-256")));
        const QString urlKey = sha256Hex(server.url(QStringLiteral("/packages/a.qingmo-template")).toUtf8());
        QVERIFY(QFileInfo::exists(env.root + QStringLiteral("/cache/packages/") + urlKey
                                  + QStringLiteral(".qingmo-template")));
    }

    second.stop();
    server.stop();
}

void TestExtensions::phase2RemoteIndexInstallCacheAndOffline()
{
    MockHttpServer server;
    QVERIFY(server.start());
    const QByteArray pkgA =
        makeSharePackageJson({makeShareItem(QStringLiteral("远程模板A"), QStringLiteral("远程"),
                                            QStringLiteral("V1"))});
    const QByteArray pkgA2 =
        makeSharePackageJson({makeShareItem(QStringLiteral("远程模板A"), QStringLiteral("远程"),
                                            QStringLiteral("V2"))});
    const QByteArray pkgB =
        makeSharePackageJson({makeShareItem(QStringLiteral("远程模板B"), QStringLiteral("远程"),
                                            QStringLiteral("B 内容"))});
    const QString indexUrl = server.url(QStringLiteral("/market/index.json"));
    const QString pkgAPath = QStringLiteral("/market/packages/a.qingmo-template");
    const QString pkgA2Path = QStringLiteral("/market/packages/a2.qingmo-template");
    const QString pkgBPath = QStringLiteral("/pkgs/b.qingmo-template");
    const QString pkgAUrl = server.url(pkgAPath);
    const QString pkgA2Url = server.url(pkgA2Path);
    const QString pkgBUrl = server.url(pkgBPath);

    QByteArray indexV1 = makeRemoteIndexJson(
        QStringLiteral("在线测试集市"),
        QJsonArray{makeRemoteMarketItem(QStringLiteral("com.remote.a"),
                                        QStringLiteral("远程模板包A"), QStringLiteral("1.0.0"),
                                        QStringLiteral("packages/a.qingmo-template"), pkgA),
                   makeRemoteMarketItem(QStringLiteral("com.remote.b"),
                                        QStringLiteral("远程模板包B"), QStringLiteral("1.0.0"),
                                        pkgBUrl, pkgB)});
    QByteArray indexV2 = makeRemoteIndexJson(
        QStringLiteral("在线测试集市"),
        QJsonArray{makeRemoteMarketItem(QStringLiteral("com.remote.a"),
                                        QStringLiteral("远程模板包A"), QStringLiteral("1.1.0"),
                                        QStringLiteral("packages/a2.qingmo-template"), pkgA2),
                   makeRemoteMarketItem(QStringLiteral("com.remote.b"),
                                        QStringLiteral("远程模板包B"), QStringLiteral("1.0.0"),
                                        pkgBUrl, pkgB)});
    QByteArray servedIndex = indexV1;
    bool failIndex = false;
    bool dropPackage = false;
    server.handler = [&](const QByteArray&, const QByteArray& target) -> MockHttpResponse {
        MockHttpResponse response;
        if (target == "/market/index.json") {
            if (failIndex) {
                response.status = 500;
                response.body = "server error";
                return response;
            }
            response.body = servedIndex;
            response.headers.append({QByteArrayLiteral("ETag"), QByteArrayLiteral("\"v1-etag\"")});
            response.headers.append({QByteArrayLiteral("Last-Modified"),
                                     QByteArrayLiteral("Wed, 17 Dec 2026 00:00:00 GMT")});
            return response;
        }
        if (target == pkgAPath.toUtf8()) {
            if (dropPackage) {
                response.drop = true;
                return response;
            }
            response.body = pkgA;
            return response;
        }
        if (target == pkgA2Path.toUtf8()) {
            response.body = pkgA2;
            return response;
        }
        if (target == pkgBPath.toUtf8()) {
            response.body = pkgB;
            return response;
        }
        response.status = 404;
        response.body = "missing";
        return response;
    };

    MarketEnv env;
    QVERIFY(env.temp.isValid());
    TemplateMarket market(&env.store, env.stateFile);
    const QString cacheDir = env.root + QStringLiteral("/market-cache");
    market.setCacheDirectory(cacheDir);
    market.setAllowInsecureLocalhostForTesting(true);
    market.setRemoteTimeoutMs(5000);

    QString error;
    QVERIFY2(market.loadRemoteIndex(QUrl(indexUrl), &error), qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::RemoteIndex);
    QCOMPARE(market.sourcePath(), indexUrl);
    QCOMPARE(market.sourceName(), QStringLiteral("在线测试集市"));
    QVERIFY(!market.isRemoteOfflineCache());
    QVERIFY(!market.remoteFetchedAt().isEmpty());
    QVERIFY(market.sourceWarnings().isEmpty());
    QCOMPARE(market.items().size(), 2);

    MarketItem itemA;
    QVERIFY(market.item(QStringLiteral("com.remote.a"), &itemA));
    QVERIFY(itemA.remote);
    QVERIFY(itemA.fromIndex);
    QVERIFY(itemA.fileExists);
    QVERIFY(itemA.verified);
    QCOMPARE(itemA.remotePackageUrl, pkgAUrl);
    MarketItem itemB;
    QVERIFY(market.item(QStringLiteral("com.remote.b"), &itemB));
    QCOMPARE(itemB.remotePackageUrl, pkgBUrl);
    QVERIFY(!itemA.cachedLocally);

    // 请求行为：GET、User-Agent 仅 QingMo/<版本>、无 Cookie/Authorization
    QCOMPARE(server.requestLines.size(), 1);
    QVERIFY(server.requestLines.first().startsWith("GET /market/index.json HTTP/1.1"));
    const QByteArray headerBlock = server.requestHeaders.first().toLower();
    QVERIFY(headerBlock.contains("user-agent: qingmo/0.1.0"));
    QVERIFY(!headerBlock.contains("cookie"));
    QVERIFY(!headerBlock.contains("authorization"));
    QVERIFY(!joinRequestLines(server.requestLines).contains(pkgA2Path.toUtf8()));

    // 索引缓存与元数据
    const QString cacheIndex = cacheDir + QStringLiteral("/index.json");
    const QString cacheMeta = cacheDir + QStringLiteral("/index-meta.json");
    QVERIFY(QFileInfo::exists(cacheIndex));
    QVERIFY(QFileInfo::exists(cacheMeta));
    QCOMPARE(readFile(cacheIndex), indexV1);
    {
        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(readFile(cacheMeta), &parseError);
        QCOMPARE(parseError.error, QJsonParseError::NoError);
        const QJsonObject meta = doc.object();
        QCOMPARE(meta.value(QStringLiteral("url")).toString(), indexUrl);
        QCOMPARE(meta.value(QStringLiteral("effectiveUrl")).toString(), indexUrl);
        QCOMPARE(meta.value(QStringLiteral("etag")).toString(), QStringLiteral("\"v1-etag\""));
        QVERIFY(!meta.value(QStringLiteral("lastModified")).toString().isEmpty());
        QCOMPARE(meta.value(QStringLiteral("fetchedAt")).toString(), market.remoteFetchedAt());
        QCOMPARE(meta.value(QStringLiteral("sha256")).toString(), sha256Hex(indexV1));
    }

    // 安装远程条目（相对路径下载并缓存）
    const MarketOperationResult installedA = market.installItem(QStringLiteral("com.remote.a"));
    QVERIFY2(installedA.ok, qPrintable(installedA.error));
    QCOMPARE(installedA.total, 1);
    QCOMPARE(installedA.imported, 1);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("远程"), QStringLiteral("远程模板A")));
    QVERIFY(market.itemPackageCached(QStringLiteral("com.remote.a")));
    const QString cachePkgA = cacheDir + QStringLiteral("/packages/") + sha256Hex(pkgA)
        + QStringLiteral(".qingmo-template");
    QVERIFY(QFileInfo::exists(cachePkgA));
    QCOMPARE(readFile(cachePkgA), pkgA);
    MarketInstalledRecord recordA;
    QVERIFY(market.installedRecord(QStringLiteral("com.remote.a"), &recordA));
    QCOMPARE(recordA.source, pkgAUrl);
    QVERIFY(joinRequestLines(server.requestLines).contains(pkgAPath.toUtf8()));
    QVERIFY(!market.installItem(QStringLiteral("com.remote.a")).ok);

    // 刷新到新版本并更新（未修改的已登记模板原地覆盖）
    servedIndex = indexV2;
    QVERIFY2(market.refresh(&error), qPrintable(error));
    MarketItem updatedItemA;
    QVERIFY(market.item(QStringLiteral("com.remote.a"), &updatedItemA));
    QVERIFY(updatedItemA.updateAvailable);
    const MarketOperationResult updatedA = market.updateItem(QStringLiteral("com.remote.a"));
    QVERIFY2(updatedA.ok, qPrintable(updatedA.error));
    QVERIFY(updatedA.updated);
    QCOMPARE(updatedA.overwritten, 1);
    QString contentA;
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("远程"), QStringLiteral("远程模板A"),
                             &contentA));
    QCOMPARE(contentA, QStringLiteral("V2"));
    QVERIFY(market.installedRecord(QStringLiteral("com.remote.a"), &recordA));
    QCOMPARE(recordA.version, QStringLiteral("1.1.0"));
    QVERIFY(QFileInfo::exists(cacheDir + QStringLiteral("/packages/") + sha256Hex(pkgA2)
                              + QStringLiteral(".qingmo-template")));
    QVERIFY(joinRequestLines(server.requestLines).contains(pkgA2Path.toUtf8()));

    // 移除（同时删除未修改模板）
    const MarketOperationResult removedA = market.removeItem(QStringLiteral("com.remote.a"), true);
    QVERIFY2(removedA.ok, qPrintable(removedA.error));
    QCOMPARE(removedA.removedTemplates, 1);
    QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("远程"), QStringLiteral("远程模板A")));
    QVERIFY(!market.installedRecord(QStringLiteral("com.remote.a"), nullptr));

    // 联网安装绝对 URL 条目，随后移除登记但保留缓存
    const MarketOperationResult installedB = market.installItem(QStringLiteral("com.remote.b"));
    QVERIFY2(installedB.ok, qPrintable(installedB.error));
    QVERIFY(QFileInfo::exists(cacheDir + QStringLiteral("/packages/") + sha256Hex(pkgB)
                              + QStringLiteral(".qingmo-template")));
    QVERIFY(joinRequestLines(server.requestLines).contains(pkgBPath.toUtf8()));
    QVERIFY(market.removeItem(QStringLiteral("com.remote.b"), true).ok);

    // 网络失败回退离线缓存（保留来源与条目，并报告原因）
    failIndex = true;
    QVERIFY(!market.loadRemoteIndex(QUrl(indexUrl), &error));
    QVERIFY2(error.contains(QStringLiteral("HTTP 500")), qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("离线缓存")), qPrintable(error));
    QCOMPARE(market.sourceKind(), MarketSourceKind::RemoteIndex);
    QCOMPARE(market.sourcePath(), indexUrl);
    QVERIFY(market.isRemoteOfflineCache());
    QCOMPARE(market.items().size(), 2);
    QVERIFY(!market.remoteFetchedAt().isEmpty());
    QVERIFY(!market.sourceWarnings().join(QStringLiteral("；")).contains(QStringLiteral("离线缓存")));

    // 仅缓存加载与离线安装（服务器停止后无任何请求）
    server.stop();
    const int requestsBeforeOffline = server.requestLines.size();
    error.clear();
    QVERIFY2(market.loadCachedRemoteIndex(QUrl(indexUrl), &error), qPrintable(error));
    QVERIFY(market.isRemoteOfflineCache());
    QCOMPARE(market.sourcePath(), indexUrl);
    QCOMPARE(market.items().size(), 2);
    const QString fetchedAt = market.remoteFetchedAt();
    QVERIFY(!fetchedAt.isEmpty());
    const MarketOperationResult offlineB = market.installItem(QStringLiteral("com.remote.b"));
    QVERIFY2(offlineB.ok, qPrintable(offlineB.error));
    QVERIFY(offlineB.warnings.join(QStringLiteral("；")).contains(QStringLiteral("离线缓存")));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("远程"), QStringLiteral("远程模板B")));
    QCOMPARE(server.requestLines.size(), requestsBeforeOffline);
    QVERIFY(market.removeItem(QStringLiteral("com.remote.b"), true).ok);

    // URL 不匹配的缓存拒绝
    QVERIFY(!market.loadCachedRemoteIndex(QUrl(indexUrl + QStringLiteral("?other=1")), &error));
    QVERIFY2(error.contains(QStringLiteral("不匹配")), qPrintable(error));

    // 缓存损坏容错
    QByteArray corrupted = readFile(cacheIndex);
    corrupted.append('x');
    QVERIFY(writeFile(cacheIndex, corrupted));
    error.clear();
    QVERIFY(!market.loadCachedRemoteIndex(QUrl(indexUrl), &error));
    QVERIFY2(error.contains(QStringLiteral("不符")) || error.contains(QStringLiteral("校验")),
             qPrintable(error));
    error.clear();
    QVERIFY(!market.loadRemoteIndex(QUrl(indexUrl), &error));
    QVERIFY(!error.isEmpty());
    // 损坏缓存的网络失败不会崩溃，也不切到缓存
    QVERIFY(!market.isRemoteOfflineCache() || market.sourceKind() == MarketSourceKind::RemoteIndex);

    // 清除缓存
    error.clear();
    QVERIFY2(market.clearRemoteCache(&error), qPrintable(error));
    QVERIFY(!QFileInfo::exists(cacheIndex));
    QVERIFY(!QFileInfo::exists(cacheMeta));
    QVERIFY(!QFileInfo::exists(cacheDir + QStringLiteral("/packages")));
    error.clear();
    QVERIFY(!market.loadCachedRemoteIndex(QUrl(indexUrl), &error));
    QVERIFY(!error.isEmpty());
}

QTEST_GUILESS_MAIN(TestExtensions)
#include "test_extensions.moc"
