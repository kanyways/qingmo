// QingMo - 扩展管理对话框离屏 GUI 测试（插件管理 / 离线模板集市）
#include "extensions/pluginmanager.h"
#include "extensions/pluginmanifest.h"
#include "extensions/templatemarket.h"
#include "knowledge/templatestore.h"
#include "theme.h"
#include "ui/extensionuistyle.h"
#include "ui/pluginmanagerdialog.h"
#include "ui/templatemarketdialog.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QWidget>
#include <QtTest>
#include <functional>
#include <memory>

using namespace qingmo;

namespace {

/** 列表项保存插件来源路径的数据角色（与实现约定一致，仅用于定位）。 */
constexpr int kTestPluginPathRole = Qt::UserRole + 20;

// ---------- 文件与路径辅助 ----------

QByteArray readFileData(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

bool writeFileData(const QString& path, const QByteArray& data)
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

bool copyFileTo(const QString& source, const QString& destination)
{
    if (!QFileInfo::exists(source)) {
        return false;
    }
    const QString parent = QFileInfo(destination).absolutePath();
    if (!parent.isEmpty() && !QDir().mkpath(parent)) {
        return false;
    }
    if (QFileInfo::exists(destination)) {
        QFile::remove(destination);
    }
    return QFile::copy(source, destination);
}

bool copyDirRecursive(const QString& sourceDir, const QString& destinationDir)
{
    QDir src(sourceDir);
    if (!src.exists()) {
        return false;
    }
    if (!QDir().mkpath(destinationDir)) {
        return false;
    }
    const QFileInfoList entries =
        src.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo& entry : entries) {
        const QString target = destinationDir + QLatin1Char('/') + entry.fileName();
        if (entry.isDir()) {
            if (!copyDirRecursive(entry.absoluteFilePath(), target)) {
                return false;
            }
        } else if (entry.isFile()) {
            if (!copyFileTo(entry.absoluteFilePath(), target)) {
                return false;
            }
        }
    }
    return true;
}

QString examplesRoot()
{
    return QStringLiteral(QINGMO_SOURCE_DIR) + QStringLiteral("/examples");
}

QString examplePluginDir()
{
    return examplesRoot() + QStringLiteral("/plugins/student-kit");
}

QString exampleThemeDemoDir()
{
    return examplesRoot() + QStringLiteral("/plugins/theme-demo");
}

/** UI 测试用本地 mock HTTP 响应。 */
struct UiMockHttpResponse {
    int status = 200;
    QByteArray body;
    QVector<QPair<QByteArray, QByteArray>> headers;
};

/** UI 测试用本地 mock HTTP 服务器。 */
struct UiMockHttpServer {
    QTcpServer server;
    QVector<QByteArray> requestLines;
    QList<QPointer<QTcpSocket>> sockets;
    std::function<UiMockHttpResponse(const QByteArray& target)> handler;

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
                                     const QList<QByteArray> lines = buffer->left(headerEnd).split('\n');
                                     const QByteArray requestLine =
                                         lines.isEmpty() ? QByteArray() : lines.first().trimmed();
                                     requestLines.append(requestLine);
                                     const QByteArray target = requestLine.split(' ').value(1);
                                     UiMockHttpResponse response;
                                     if (handler) {
                                         response = handler(target);
                                     }
                                     const QByteArray statusText =
                                         response.status == 200 ? "OK"
                                         : (response.status == 404 ? "Not Found"
                                         : (response.status == 500 ? "Internal Server Error"
                                                                   : "Status"));
                                     QByteArray raw = "HTTP/1.1 " + QByteArray::number(response.status)
                                         + " " + statusText + "\r\n";
                                     for (const auto& header : response.headers) {
                                         raw += header.first + ": " + header.second + "\r\n";
                                     }
                                     raw += "Content-Length: "
                                         + QByteArray::number(response.body.size())
                                         + "\r\nConnection: close\r\n\r\n";
                                     raw += response.body;
                                     socket->write(raw);
                                     socket->flush();
                                     socket->disconnectFromHost();
                                 });
            }
        });
        return true;
    }

    QString url(const QString& path) const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()) + path;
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

QString examplePluginBundle()
{
    return examplesRoot() + QStringLiteral("/plugins/student-kit.qingmo-plugin");
}

QString exampleMarketDir()
{
    return examplesRoot() + QStringLiteral("/market");
}

QString exampleMarketIndex()
{
    return exampleMarketDir() + QStringLiteral("/offline-market.json");
}

QString exampleAcademicPackage()
{
    return exampleMarketDir() + QStringLiteral("/packages/academic.qingmo-template");
}

QString sha256HexOf(const QByteArray& data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

/**
 * 拷贝示例插件目录并覆盖 plugin.json 顶层字段，用于构造变体/不兼容插件。
 */
bool writePluginVariant(const QString& destinationDir, const QJsonObject& overrides)
{
    if (!copyDirRecursive(examplePluginDir(), destinationDir)) {
        return false;
    }
    const QString manifestPath = destinationDir + QStringLiteral("/plugin.json");
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(readFileData(manifestPath), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    QJsonObject manifest = doc.object();
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        manifest.insert(it.key(), it.value());
    }
    return writeFileData(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

QJsonObject makePluginManifestObject(const QString& id, const QString& name, int apiVersion = 1,
                                     const QString& qingmoVersion = QStringLiteral(">=0.1.0 <1.0.0"))
{
    QJsonObject obj;
    obj.insert(QStringLiteral("format"), QStringLiteral("qingmo-plugin"));
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("name"), name);
    obj.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    obj.insert(QStringLiteral("author"), QStringLiteral("Test Author"));
    obj.insert(QStringLiteral("license"), QStringLiteral("MIT"));
    obj.insert(QStringLiteral("description"), QStringLiteral("测试插件"));
    obj.insert(QStringLiteral("qingmoVersion"), qingmoVersion);
    obj.insert(QStringLiteral("apiVersion"), apiVersion);
    obj.insert(QStringLiteral("permissions"), QJsonArray());
    obj.insert(QStringLiteral("contributes"), QJsonObject());
    return obj;
}

bool writePluginManifestDir(const QString& dirPath, const QJsonObject& manifest)
{
    return writeFileData(dirPath + QStringLiteral("/plugin.json"),
                         QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

QJsonObject makeMarketItemObject(const QString& id, const QString& title, const QString& version,
                                 const QString& author, const QString& license,
                                 const QString& category, const QStringList& tags,
                                 const QString& summary, const QString& relPath,
                                 const QByteArray& packageBytes, bool includeShaAndSize = true,
                                 const QString& preview = QString(),
                                 bool includeInstalls = false, qint64 installs = 0)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("title"), title);
    obj.insert(QStringLiteral("version"), version);
    obj.insert(QStringLiteral("author"), author);
    obj.insert(QStringLiteral("license"), license);
    obj.insert(QStringLiteral("category"), category);
    QJsonArray tagArray;
    for (const QString& tag : tags) {
        tagArray.append(tag);
    }
    obj.insert(QStringLiteral("tags"), tagArray);
    obj.insert(QStringLiteral("summary"), summary);
    if (!preview.isEmpty()) {
        obj.insert(QStringLiteral("preview"), preview);
    }
    obj.insert(QStringLiteral("path"), relPath);
    if (includeShaAndSize && !packageBytes.isEmpty()) {
        obj.insert(QStringLiteral("sha256"), sha256HexOf(packageBytes));
        obj.insert(QStringLiteral("size"), packageBytes.size());
    }
    if (includeInstalls) {
        obj.insert(QStringLiteral("installs"), installs);
    }
    return obj;
}

bool writeMarketIndexFile(const QString& indexPath, const QString& name,
                          const QJsonArray& items)
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("qingmo-market"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("name"), name);
    root.insert(QStringLiteral("updatedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
    root.insert(QStringLiteral("items"), items);
    return writeFileData(indexPath, QJsonDocument(root).toJson(QJsonDocument::Compact));
}

QByteArray modifiedSharePackage(const QByteArray& base, const QString& contentSuffix)
{
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(base, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return QByteArray();
    }
    QJsonObject root = doc.object();
    QJsonArray templates = root.value(QStringLiteral("templates")).toArray();
    for (int i = 0; i < templates.size(); ++i) {
        QJsonObject tmpl = templates.at(i).toObject();
        tmpl.insert(QStringLiteral("content"),
                    tmpl.value(QStringLiteral("content")).toString() + contentSuffix);
        templates.replace(i, tmpl);
    }
    root.insert(QStringLiteral("templates"), templates);
    root.insert(QStringLiteral("exportedAt"), QStringLiteral("2026-12-17T01:00:00Z"));
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool storeHasTemplate(TemplateStore* store, const QString& category, const QString& name,
                      QString* content = nullptr)
{
    if (!store) {
        return false;
    }
    const QVector<SnippetTemplate> all = store->all();
    for (const SnippetTemplate& item : all) {
        if (item.category == category && item.name == name) {
            if (content) {
                *content = item.content;
            }
            return true;
        }
    }
    return false;
}

bool modifyStoredTemplate(TemplateStore* store, const QString& category, const QString& name,
                          const QString& newContent)
{
    if (!store) {
        return false;
    }
    const QVector<SnippetTemplate> all = store->all();
    for (const SnippetTemplate& entry : all) {
        if (entry.category == category && entry.name == name) {
            SnippetTemplate updated = entry;
            updated.content = newContent;
            updated.updatedAtMs = 1700000000000LL;
            if (!store->update(updated)) {
                return false;
            }
            return store->save();
        }
    }
    return false;
}

// ---------- Qt 控件定位辅助 ----------

template <typename T>
T* childOf(QObject* root, const QString& objectName)
{
    return root ? root->findChild<T*>(objectName) : nullptr;
}

QListWidgetItem* findListItemById(QListWidget* list, const QString& id, int* rowOut = nullptr)
{
    if (!list) {
        return nullptr;
    }
    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem* item = list->item(row);
        if (item && item->data(Qt::UserRole).toString() == id) {
            if (rowOut) {
                *rowOut = row;
            }
            return item;
        }
    }
    return nullptr;
}

QListWidgetItem* findListItemByBadge(QListWidget* list, const QString& badge,
                                     const QString& titleContains = QString())
{
    if (!list) {
        return nullptr;
    }
    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem* item = list->item(row);
        if (!item) {
            continue;
        }
        const QString itemBadge = item->data(ExtensionCardRole::Badge).toString();
        const QString itemTitle = item->data(ExtensionCardRole::Title).toString();
        if (itemBadge == badge
            && (titleContains.isEmpty() || itemTitle.contains(titleContains))) {
            return item;
        }
    }
    return nullptr;
}

QListWidgetItem* findListItemByPath(QListWidget* list, const QString& id, const QString& path)
{
    if (!list) {
        return nullptr;
    }
    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem* item = list->item(row);
        if (!item) {
            continue;
        }
        if (item->data(Qt::UserRole).toString() == id
            && item->data(kTestPluginPathRole).toString() == path) {
            return item;
        }
    }
    return nullptr;
}

void clickButton(QAbstractButton* button)
{
    if (!button) {
        return;
    }
    QTest::mouseClick(button, Qt::LeftButton);
    QCoreApplication::processEvents();
}

void selectComboData(QComboBox* combo, const QVariant& data)
{
    if (!combo) {
        return;
    }
    const int index = combo->findData(data);
    if (index >= 0) {
        combo->setCurrentIndex(index);
    }
    QCoreApplication::processEvents();
}

/**
 * 在模态对话框出现后点击指定按钮（用于测试 exec() 确认流程）。
 */
void scheduleModalClick(const QString& dialogObjectName, const QString& buttonObjectName,
                        bool* seen = nullptr, int remaining = 200)
{
    QTimer::singleShot(10, [dialogObjectName, buttonObjectName, seen, remaining]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (modal && modal->objectName() == dialogObjectName) {
            if (seen) {
                *seen = true;
            }
            if (auto* button = modal->findChild<QAbstractButton*>(buttonObjectName)) {
                button->click();
            }
            return;
        }
        if (remaining > 0) {
            scheduleModalClick(dialogObjectName, buttonObjectName, seen, remaining - 1);
        }
    });
}

// ---------- 截图辅助 ----------

bool screenshotsEnabled()
{
    const QByteArray value = qgetenv("QINGMO_EXTUI_SCREENSHOTS");
    return !value.isEmpty() && value != "0" && value.toLower() != "false";
}

QString screenshotsDir()
{
    const QByteArray value = qgetenv("QINGMO_EXTUI_SHOTS_DIR");
    if (!value.isEmpty()) {
        return QString::fromLocal8Bit(value);
    }
    return QStringLiteral("/tmp/extui_shots");
}

void saveShot(QWidget* widget, const QString& fileName)
{
    if (!screenshotsEnabled() || !widget) {
        return;
    }
    QCoreApplication::processEvents();
    QTest::qWait(40);
    QDir().mkpath(screenshotsDir());
    const QString path = screenshotsDir() + QLatin1Char('/') + fileName + QStringLiteral(".png");
    widget->grab().save(path);
}

void applyTheme(QWidget* widget, bool dark)
{
    const Theme theme = makeThemeById(dark ? defaultDarkThemeId() : defaultLightThemeId());
    if (auto* pluginDialog = qobject_cast<PluginManagerDialog*>(widget)) {
        pluginDialog->setTheme(theme);
    } else if (auto* marketDialog = qobject_cast<TemplateMarketDialog*>(widget)) {
        marketDialog->setTheme(theme);
    }
    QCoreApplication::processEvents();
}

// ---------- 隔离环境 ----------

struct PluginUiEnv {
    QTemporaryDir temp;
    QString root;
    QString builtinDir;
    QString userDir;
    QString stateFile;
    QString templatesFile;
    TemplateStore store;
    PluginManager manager;

    PluginUiEnv()
        : root(temp.path())
        , builtinDir(root + QStringLiteral("/builtin"))
        , userDir(root + QStringLiteral("/user"))
        , stateFile(root + QStringLiteral("/plugin-state.json"))
        , templatesFile(root + QStringLiteral("/templates.json"))
        , store(templatesFile)
        , manager(&store, builtinDir, userDir, stateFile)
    {
        QDir().mkpath(builtinDir);
        QDir().mkpath(userDir);
    }
};

struct MarketUiEnv {
    QTemporaryDir temp;
    QString root;
    QString stateFile;
    QString templatesFile;
    TemplateStore store;
    TemplateMarket market;

    MarketUiEnv()
        : root(temp.path())
        , stateFile(root + QStringLiteral("/market-state.json"))
        , templatesFile(root + QStringLiteral("/templates.json"))
        , store(templatesFile)
        , market(&store, stateFile)
    {
    }
};

/** 在 root/market 下写入单条目索引与学术模板包，返回索引路径。 */
QString prepareSingleAcademicMarket(const QString& root, const QString& version = QStringLiteral("1.2.0"),
                                    const QByteArray& packageBytes = QByteArray(),
                                    const QString& packageDirName = QStringLiteral("packages"),
                                    const QString& packageFileName = QStringLiteral("academic.qingmo-template"))
{
    const QByteArray bytes = packageBytes.isEmpty() ? readFileData(exampleAcademicPackage()) : packageBytes;
    const QString marketDir = root + QStringLiteral("/market");
    const QString relPath = packageDirName + QLatin1Char('/') + packageFileName;
    writeFileData(marketDir + QLatin1Char('/') + relPath, bytes);
    QJsonArray items;
    items.append(makeMarketItemObject(QStringLiteral("com.example.academic"),
                                      QStringLiteral("学术写作模板包"), version,
                                      QStringLiteral("Example Author"), QStringLiteral("MIT"),
                                      QStringLiteral("学术"), {QStringLiteral("论文"), QStringLiteral("引用")},
                                      QStringLiteral("开题、论文提纲与文献综述模板。"), relPath,
                                      bytes, true, QStringLiteral("# 预览\n开题报告结构与检查清单……"),
                                      true, 1200));
    const QString indexPath = marketDir + QStringLiteral("/offline-market.json");
    writeMarketIndexFile(indexPath, QStringLiteral("离线精选模板"), items);
    return indexPath;
}

// ---------- 测试类 ----------

class TestExtensionUi : public QObject
{
    Q_OBJECT

private slots:
    void pluginDialogEmptyAndRefresh();
    void pluginDialogSearchFilterErrorsAndKeyboard();
    void pluginDialogInstallConfirmAndFlow();
    void pluginDialogEnableDisableAndPolicies();
    void pluginDialogUninstallProtection();
    void marketDialogEmptyAndLocalDirectory();
    void marketDialogIndexSearchAndDetail();
    void marketDialogConflictPolicies();
    void marketDialogImportTemplatePackage();
    void marketDialogUpdateProtection();
    void marketDialogRemoveProtection();
    void marketDialogErrorStates();
    void themePaletteAndContrast();
    void visualScreenshots();
    void pluginDialogPhase2Contributions();
    void marketDialogRemotePhase2();
};

void TestExtensionUi::pluginDialogEmptyAndRefresh()
{
    PluginUiEnv env;
    QVERIFY(env.temp.isValid());

    PluginManagerDialog dialog(&env.manager);
    QCOMPARE(dialog.objectName(), QStringLiteral("PluginManagerDialog"));
    QCOMPARE(dialog.size(), QSize(720, 480));
    QCOMPARE(dialog.minimumSize(), QSize(640, 400));
    QCOMPARE(dialog.manager(), &env.manager);

    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("PluginList"));
    auto* stack = childOf<QStackedWidget>(&dialog, QStringLiteral("PluginListStack"));
    auto* emptyWidget = childOf<QWidget>(&dialog, QStringLiteral("PluginEmptyState"));
    auto* emptyTitle = childOf<QLabel>(&dialog, QStringLiteral("PluginEmptyTitle"));
    auto* emptyDesc = childOf<QLabel>(&dialog, QStringLiteral("PluginEmptyDesc"));
    auto* emptyInstall = childOf<QPushButton>(&dialog, QStringLiteral("PluginEmptyInstallButton"));
    auto* emptyClear = childOf<QPushButton>(&dialog, QStringLiteral("PluginEmptyClearButton"));
    auto* detailStack = childOf<QStackedWidget>(&dialog, QStringLiteral("PluginDetailStack"));
    auto* search = childOf<QLineEdit>(&dialog, QStringLiteral("PluginSearch"));
    auto* filter = childOf<QComboBox>(&dialog, QStringLiteral("PluginFilter"));
    auto* refreshButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginRefreshButton"));
    auto* installButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginInstallButton"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
    auto* openDirButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginOpenDirButton"));
    auto* closeButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginCloseButton"));
    auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
    auto* uninstallButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginUninstallButton"));

    QVERIFY(list && stack && emptyWidget && emptyTitle && emptyDesc && emptyInstall && emptyClear);
    QVERIFY(detailStack && search && filter && refreshButton && installButton && statusLabel);
    QVERIFY(openDirButton && closeButton && toggle && uninstallButton);

    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    QCOMPARE(list->count(), 0);
    QCOMPARE(stack->currentIndex(), 1);
    QVERIFY(emptyWidget->isVisible());
    QCOMPARE(emptyTitle->text(), QStringLiteral("尚未安装插件"));
    QVERIFY(emptyDesc->text().contains(QStringLiteral(".qingmo-plugin")));
    QVERIFY(emptyInstall->isVisible());
    QVERIFY(!emptyClear->isVisible());
    QCOMPARE(detailStack->currentIndex(), 0);
    QVERIFY(search->placeholderText().contains(QStringLiteral("搜索名称")));
    QVERIFY(!search->accessibleName().isEmpty());
    QVERIFY(!installButton->accessibleName().isEmpty());
    QVERIFY(!closeButton->accessibleName().isEmpty());
    QVERIFY(!filter->accessibleName().isEmpty());

    refreshButton->click();
    QCoreApplication::processEvents();
    QVERIFY(statusLabel->text().contains(QStringLiteral("已刷新插件列表")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("0")));

    saveShot(&dialog, QStringLiteral("plugin_empty_light"));

    // 拷贝示例插件到内置目录后刷新
    const QString builtinTarget = env.builtinDir + QStringLiteral("/student-kit");
    QVERIFY(copyDirRecursive(examplePluginDir(), builtinTarget));
    clickButton(refreshButton);
    QTRY_COMPARE(list->count(), 1);
    QCOMPARE(env.manager.plugins().size(), 1);
    PluginEntry entry;
    QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
    QVERIFY(entry.status == PluginStatus::Enabled);

    QListWidgetItem* item = list->item(0);
    QVERIFY(item != nullptr);
    QCOMPARE(item->data(Qt::UserRole).toString(), QStringLiteral("com.example.student-kit"));
    QCOMPARE(item->data(ExtensionCardRole::Title).toString(), QStringLiteral("学习笔记工具箱"));
    QCOMPARE(item->data(ExtensionCardRole::Badge).toString(), QStringLiteral("已启用"));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已刷新插件列表")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("1")));

    auto* detailName = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailName"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailBadge"));
    auto* detailId = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailId"));
    auto* detailMeta = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailMeta"));
    auto* detailDescription = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailDescription"));
    auto* detailPath = childOf<QLineEdit>(&dialog, QStringLiteral("PluginDetailPath"));
    auto* contributions = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailContributions"));
    auto* permissionsRow = childOf<QWidget>(&dialog, QStringLiteral("PluginPermissionsRow"));
    auto* shaLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailSha"));
    QVERIFY(detailName && detailBadge && detailId && detailMeta && detailDescription);
    QVERIFY(detailPath && contributions && permissionsRow && shaLabel);

    QCOMPARE(dialog.selectedPluginId(), QStringLiteral("com.example.student-kit"));
    QCOMPARE(detailStack->currentIndex(), 1);
    QCOMPARE(detailName->text(), QStringLiteral("学习笔记工具箱"));
    QCOMPARE(detailBadge->text(), QStringLiteral("已启用"));
    QVERIFY(detailId->text().contains(QStringLiteral("com.example.student-kit")));
    QVERIFY(detailMeta->text().contains(QStringLiteral("1.0.0")));
    QVERIFY(detailMeta->text().contains(QStringLiteral("Example Author")));
    QVERIFY(detailMeta->text().contains(QStringLiteral("MIT")));
    QVERIFY(detailDescription->text().contains(QStringLiteral("提供学习笔记模板")));
    QVERIFY(detailPath->isReadOnly());
    QVERIFY(detailPath->text().contains(QStringLiteral("student-kit")));
    QVERIFY(contributions->text().contains(QStringLiteral("2 个模板")));
    QVERIFY(contributions->text().contains(QStringLiteral("2 个命令")));
    QVERIFY(contributions->text().contains(QStringLiteral("复习提纲")));
    QVERIFY(permissionsRow->findChildren<QLabel*>().size() >= 2);
    QVERIFY(shaLabel->text().contains(QStringLiteral("SHA-256")));
    QVERIFY(toggle->isChecked());
    QVERIFY(toggle->isEnabled());
    QVERIFY(!uninstallButton->isEnabled());
    QVERIFY(uninstallButton->toolTip().contains(QStringLiteral("内置插件不可卸载")));

    // 关闭再打开保留选中项（仅本次会话）
    dialog.hide();
    QCoreApplication::processEvents();
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();
    QCOMPARE(dialog.selectedPluginId(), QStringLiteral("com.example.student-kit"));
    QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.student-kit")));
    QVERIFY(!dialog.selectPlugin(QStringLiteral("com.example.not-exist")));

    // Esc 关闭
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QTRY_VERIFY(!dialog.isVisible());
    QCOMPARE(dialog.result(), int(QDialog::Rejected));
}

void TestExtensionUi::pluginDialogSearchFilterErrorsAndKeyboard()
{
    PluginUiEnv env;
    QVERIFY(env.temp.isValid());
    QVERIFY(copyDirRecursive(examplePluginDir(), env.builtinDir + QStringLiteral("/student-kit")));
    QVERIFY(writeFileData(env.userDir + QStringLiteral("/broken/plugin.json"),
                          QByteArrayLiteral("{ not valid json")));
    QVERIFY(writePluginVariant(
        env.userDir + QStringLiteral("/old-kit"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("com.example.old-kit")},
                    {QStringLiteral("name"), QStringLiteral("旧版工具箱")},
                    {QStringLiteral("apiVersion"), 2}}));
    QVERIFY(copyDirRecursive(examplePluginDir(), env.userDir + QStringLiteral("/duplicate")));
    env.manager.scan();

    PluginManagerDialog dialog(&env.manager);
    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("PluginList"));
    auto* stack = childOf<QStackedWidget>(&dialog, QStringLiteral("PluginListStack"));
    auto* emptyTitle = childOf<QLabel>(&dialog, QStringLiteral("PluginEmptyTitle"));
    auto* emptyClear = childOf<QPushButton>(&dialog, QStringLiteral("PluginEmptyClearButton"));
    auto* search = childOf<QLineEdit>(&dialog, QStringLiteral("PluginSearch"));
    auto* filter = childOf<QComboBox>(&dialog, QStringLiteral("PluginFilter"));
    auto* detailName = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailName"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailBadge"));
    auto* detailError = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailError"));
    auto* contributions = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailContributions"));
    auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
    auto* uninstallButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginUninstallButton"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
    auto* refreshButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginRefreshButton"));
    QVERIFY(list && stack && emptyTitle && emptyClear && search && filter);
    QVERIFY(detailName && detailBadge && detailError && contributions && toggle && uninstallButton);
    QVERIFY(statusLabel && refreshButton);

    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    QCOMPARE(list->count(), 4);
    QListWidgetItem* builtinItem =
        findListItemByBadge(list, QStringLiteral("已启用"), QStringLiteral("学习笔记工具箱"));
    QListWidgetItem* conflictItem =
        findListItemByBadge(list, QStringLiteral("冲突"), QStringLiteral("学习笔记工具箱"));
    QListWidgetItem* incompatibleItem =
        findListItemByBadge(list, QStringLiteral("不兼容"), QStringLiteral("旧版工具箱"));
    QListWidgetItem* invalidItem = findListItemByBadge(list, QStringLiteral("异常"));
    QVERIFY(builtinItem && conflictItem && incompatibleItem && invalidItem);
    QCOMPARE(builtinItem->data(Qt::UserRole).toString(), QStringLiteral("com.example.student-kit"));
    QCOMPARE(conflictItem->data(kTestPluginPathRole).toString(),
             env.userDir + QStringLiteral("/duplicate"));
    QVERIFY(invalidItem->data(ExtensionCardRole::Title).toString().contains(QStringLiteral("broken")));

    // 状态筛选
    selectComboData(filter, 1);
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(ExtensionCardRole::Badge).toString(), QStringLiteral("已启用"));
    selectComboData(filter, 2);
    QCOMPARE(list->count(), 0);
    QCOMPARE(stack->currentIndex(), 1);
    QCOMPARE(emptyTitle->text(), QStringLiteral("没有匹配的插件"));
    QVERIFY(emptyClear->isVisible());
    clickButton(emptyClear);
    QCOMPARE(filter->currentIndex(), 0);
    QCOMPARE(list->count(), 4);
    selectComboData(filter, 3);
    QCOMPARE(list->count(), 3);
    selectComboData(filter, 0);
    QCOMPARE(list->count(), 4);

    // 搜索过滤
    search->setText(QStringLiteral("旧版"));
    QCOMPARE(list->count(), 1);
    QCOMPARE(dialog.selectedPluginId(), QStringLiteral("com.example.old-kit"));
    QCOMPARE(detailName->text(), QStringLiteral("旧版工具箱"));
    QCOMPARE(detailBadge->text(), QStringLiteral("不兼容"));
    QVERIFY(detailError->isVisible());
    QVERIFY(detailError->text().contains(QStringLiteral("不兼容"))
            || detailError->text().contains(QStringLiteral("API")));
    QVERIFY(!toggle->isEnabled());
    search->setText(QStringLiteral("zzzz-no-match"));
    QCOMPARE(list->count(), 0);
    QCOMPARE(stack->currentIndex(), 1);
    QCOMPARE(emptyTitle->text(), QStringLiteral("没有匹配的插件"));
    clickButton(emptyClear);
    QCOMPARE(search->text(), QString());
    QCOMPARE(list->count(), 4);

    // 选中无效插件：错误详情与不可启用/不可卸载
    QVERIFY(dialog.selectPlugin(QStringLiteral("broken")));
    QCOMPARE(detailBadge->text(), QStringLiteral("异常"));
    QVERIFY(detailError->isVisible());
    QVERIFY(detailError->text().contains(QStringLiteral("错误详情")));
    QVERIFY(contributions->text().contains(QStringLiteral("无法解析 manifest")));
    QVERIFY(!toggle->isEnabled());
    QVERIFY(!uninstallButton->isEnabled());
    QVERIFY(uninstallButton->toolTip().contains(QStringLiteral("无法在此卸载")));

    // 同 ID 冲突条目：按来源路径切换后显示冲突条目自身状态与错误
    selectComboData(filter, 0);
    search->clear();
    QCoreApplication::processEvents();
    QListWidgetItem* conflictRow = findListItemByPath(
        list, QStringLiteral("com.example.student-kit"), env.userDir + QStringLiteral("/duplicate"));
    QVERIFY(conflictRow != nullptr);
    list->setCurrentItem(conflictRow);
    QCoreApplication::processEvents();
    QCOMPARE(detailBadge->text(), QStringLiteral("冲突"));
    QVERIFY(detailError->isVisible());
    QVERIFY(detailError->text().contains(QStringLiteral("冲突")));
    QVERIFY(!toggle->isEnabled());
    QVERIFY(!uninstallButton->isEnabled());
    QVERIFY(uninstallButton->toolTip().contains(QStringLiteral("冲突条目不可卸载")));

    // 刷新发现新插件
    QVERIFY(writePluginVariant(
        env.userDir + QStringLiteral("/new-kit"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("com.example.new-kit")},
                    {QStringLiteral("name"), QStringLiteral("新插件")},
                    {QStringLiteral("version"), QStringLiteral("1.2.0")}}));
    clickButton(refreshButton);
    QTRY_COMPARE(list->count(), 5);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已刷新插件列表")));

    // 快捷键 Ctrl+F 聚焦搜索
    dialog.activateWindow();
    list->setFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(&dialog, Qt::Key_F, Qt::ControlModifier);
    QTRY_VERIFY(search->hasFocus());

    // 上下方向键切换选中项
    search->clear();
    QCoreApplication::processEvents();
    const QString beforeId = dialog.selectedPluginId();
    list->setFocus();
    list->setCurrentRow(0);
    QCoreApplication::processEvents();
    const QString firstId = dialog.selectedPluginId();
    QTest::keyClick(list, Qt::Key_Down);
    QCoreApplication::processEvents();
    QVERIFY(dialog.selectedPluginId() != firstId || beforeId.isEmpty());
    QVERIFY(list->currentRow() == 1);

    // Space 切换内置插件启用状态（无需确认），再次 Space 重新启用
    QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.student-kit")));
    QCoreApplication::processEvents();
    QVERIFY(toggle->isChecked());
    list->setFocus();
    QTest::keyClick(list, Qt::Key_Space);
    QTRY_VERIFY(!toggle->isChecked());
    PluginEntry entry;
    QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
    QVERIFY(entry.status == PluginStatus::Disabled);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已停用插件")));

    list->setFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(list, Qt::Key_Space);
    QTRY_VERIFY(toggle->isChecked());
    QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
    QVERIFY(entry.status == PluginStatus::Enabled);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已启用插件")));

    saveShot(&dialog, QStringLiteral("plugin_conflict_light"));
}

void TestExtensionUi::pluginDialogInstallConfirmAndFlow()
{
    // 1) 冲突预览弹窗：Overwrite 需二次勾选确认
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate existing;
        existing.category = QStringLiteral("学习");
        existing.name = QStringLiteral("复习提纲");
        existing.content = QStringLiteral("本地已有内容");
        QString error;
        QVERIFY2(env.store.add(&existing, &error), qPrintable(error));
        QVERIFY(env.store.save());

        const PluginPackagePreview preview = env.manager.inspectPackage(examplePluginBundle());
        QVERIFY2(preview.ok, qPrintable(preview.error));
        QVERIFY(preview.compatible);
        QCOMPARE(preview.templateCount, 2);
        QCOMPARE(preview.conflictingTemplateCount, 1);
        QVERIFY(preview.conflictingTemplateNames.contains(QStringLiteral("学习 / 复习提纲")));
        QCOMPARE(preview.commandCount, 2);
        QVERIFY(preview.permissionNames.contains(QStringLiteral("templates")));

        PluginInstallConfirmDialog confirm(preview);
        confirm.show();
        QTRY_VERIFY(confirm.isVisible());
        QCoreApplication::processEvents();
        auto* policyRow = childOf<QWidget>(&confirm, QStringLiteral("PluginInstallPolicyRow"));
        auto* policyCombo = childOf<QComboBox>(&confirm, QStringLiteral("PluginInstallPolicyCombo"));
        auto* overwriteBox = childOf<QCheckBox>(&confirm, QStringLiteral("PluginInstallOverwriteConfirm"));
        auto* cancelButton = childOf<QPushButton>(&confirm, QStringLiteral("PluginInstallCancelButton"));
        auto* onlyButton = childOf<QPushButton>(&confirm, QStringLiteral("PluginInstallOnlyButton"));
        auto* enableButton = childOf<QPushButton>(&confirm, QStringLiteral("PluginInstallEnableButton"));
        QVERIFY(policyRow && policyCombo && overwriteBox && cancelButton && onlyButton && enableButton);
        QVERIFY(policyRow->isVisible());
        QVERIFY(confirm.conflictPolicy() == TemplateImportConflictPolicy::Rename);
        QVERIFY(onlyButton->isEnabled());
        QVERIFY(enableButton->isEnabled());
        QVERIFY(!overwriteBox->isVisible());

        selectComboData(policyCombo, static_cast<int>(TemplateImportConflictPolicy::Overwrite));
        QVERIFY(overwriteBox->isVisible());
        QVERIFY(!enableButton->isEnabled());
        QVERIFY(!enableButton->toolTip().isEmpty());
        clickButton(overwriteBox);
        QVERIFY(overwriteBox->isChecked());
        QVERIFY(enableButton->isEnabled());
        QVERIFY(confirm.conflictPolicy() == TemplateImportConflictPolicy::Overwrite);
        clickButton(enableButton);
        QTRY_VERIFY(!confirm.isVisible());
        QVERIFY(confirm.choice() == PluginInstallConfirmDialog::Choice::InstallAndEnable);
        QVERIFY(confirm.enableAfterInstall());
        QVERIFY(confirm.conflictPolicy() == TemplateImportConflictPolicy::Overwrite);
    }

    // 2) 不兼容与无效包预览状态
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        const QString incompatibleDir = env.temp.filePath(QStringLiteral("incompat-kit"));
        QVERIFY(writePluginVariant(incompatibleDir,
                                   QJsonObject{{QStringLiteral("qingmoVersion"),
                                                QStringLiteral(">=9.0.0")}}));
        const PluginPackagePreview incompatiblePreview = env.manager.inspectPackage(incompatibleDir);
        QVERIFY(incompatiblePreview.ok);
        QVERIFY(!incompatiblePreview.compatible);
        QVERIFY(!incompatiblePreview.incompatibilityReason.isEmpty());

        PluginInstallConfirmDialog incompatibleDialog(incompatiblePreview);
        incompatibleDialog.show();
        QTRY_VERIFY(incompatibleDialog.isVisible());
        QCoreApplication::processEvents();
        auto* onlyButton = childOf<QPushButton>(&incompatibleDialog, QStringLiteral("PluginInstallOnlyButton"));
        auto* enableButton = childOf<QPushButton>(&incompatibleDialog, QStringLiteral("PluginInstallEnableButton"));
        auto* compatBanner = childOf<QLabel>(&incompatibleDialog, QStringLiteral("PluginInstallCompatBanner"));
        QVERIFY(onlyButton && enableButton && compatBanner);
        QVERIFY(compatBanner->isVisible());
        QVERIFY(compatBanner->text().contains(QStringLiteral("不兼容")));
        QVERIFY(onlyButton->isEnabled());
        QVERIFY(!enableButton->isEnabled());
        QVERIFY(enableButton->toolTip().contains(QStringLiteral("不兼容")));
        clickButton(onlyButton);
        QTRY_VERIFY(!incompatibleDialog.isVisible());
        QVERIFY(incompatibleDialog.choice() == PluginInstallConfirmDialog::Choice::InstallOnly);
        QVERIFY(!incompatibleDialog.enableAfterInstall());

        const QString brokenDir = env.temp.filePath(QStringLiteral("broken-pack"));
        QVERIFY(writeFileData(brokenDir + QStringLiteral("/plugin.json"), QByteArrayLiteral("{")));
        const PluginPackagePreview invalidPreview = env.manager.inspectPackage(brokenDir);
        QVERIFY(!invalidPreview.ok);
        QVERIFY(!invalidPreview.error.isEmpty());
        PluginInstallConfirmDialog invalidDialog(invalidPreview);
        invalidDialog.show();
        QTRY_VERIFY(invalidDialog.isVisible());
        QCoreApplication::processEvents();
        auto* errorBanner = childOf<QLabel>(&invalidDialog, QStringLiteral("PluginInstallErrorBanner"));
        auto* invalidOnly = childOf<QPushButton>(&invalidDialog, QStringLiteral("PluginInstallOnlyButton"));
        auto* invalidEnable = childOf<QPushButton>(&invalidDialog, QStringLiteral("PluginInstallEnableButton"));
        auto* invalidCancel = childOf<QPushButton>(&invalidDialog, QStringLiteral("PluginInstallCancelButton"));
        QVERIFY(errorBanner && invalidOnly && invalidEnable && invalidCancel);
        QVERIFY(errorBanner->isVisible());
        QVERIFY(!errorBanner->text().isEmpty());
        QVERIFY(!invalidOnly->isVisible());
        QVERIFY(!invalidEnable->isVisible());
        QCOMPARE(invalidCancel->text(), QStringLiteral("关闭"));
        clickButton(invalidCancel);
        QTRY_VERIFY(!invalidDialog.isVisible());
        QVERIFY(invalidDialog.choice() == PluginInstallConfirmDialog::Choice::Cancel);
    }

    // 3) 安装示例 .qingmo-plugin：默认仅安装禁用，再安装同版本失败
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();

        auto* list = childOf<QListWidget>(&dialog, QStringLiteral("PluginList"));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
        auto* uninstallButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginUninstallButton"));
        auto* detailName = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailName"));
        auto* detailPath = childOf<QLineEdit>(&dialog, QStringLiteral("PluginDetailPath"));
        QVERIFY(list && statusLabel && toggle && uninstallButton && detailName && detailPath);

        QString error;
        const PluginInstallResult result =
            dialog.installFromPath(examplePluginBundle(), false, true,
                                   TemplateImportConflictPolicy::Rename, &error);
        QVERIFY2(result.ok, qPrintable(result.error));
        QVERIFY(error.isEmpty());
        QCOMPARE(result.pluginId, QStringLiteral("com.example.student-kit"));
        QVERIFY(!result.enabled);
        QVERIFY(!result.upgraded);
        QCOMPARE(env.store.all().size(), 0);
        QVERIFY(env.manager.enabledCommands().isEmpty());

        PluginEntry entry;
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Disabled);
        QVERIFY(entry.source == PluginSource::User);
        QCOMPARE(dialog.selectedPluginId(), QStringLiteral("com.example.student-kit"));
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->data(ExtensionCardRole::Badge).toString(), QStringLiteral("已停用"));
        QCOMPARE(detailName->text(), QStringLiteral("学习笔记工具箱"));
        QVERIFY(!toggle->isChecked());
        QVERIFY(toggle->isEnabled());
        QVERIFY(uninstallButton->isEnabled());
        QVERIFY(detailPath->text().contains(env.userDir));
        QVERIFY(statusLabel->text().contains(QStringLiteral("已安装插件")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("默认未启用")));

        // 同版本重复安装失败，内联错误不崩溃
        const PluginInstallResult duplicate =
            dialog.installFromPath(examplePluginBundle(), false, true,
                                   TemplateImportConflictPolicy::Rename, &error);
        QVERIFY(!duplicate.ok);
        QVERIFY(!duplicate.error.isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(statusLabel->text().contains(QStringLiteral("安装失败")));
        QCOMPARE(list->count(), 1);
    }

    // 4) promptInstall 确认框取消与“安装并启用”路径（Rename 冲突重命名）
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate existing;
        existing.category = QStringLiteral("学习");
        existing.name = QStringLiteral("复习提纲");
        existing.content = QStringLiteral("本地模板内容");
        QString error;
        QVERIFY2(env.store.add(&existing, &error), qPrintable(error));
        QVERIFY(env.store.save());

        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();

        bool cancelSeen = false;
        scheduleModalClick(QStringLiteral("PluginInstallConfirmDialog"),
                           QStringLiteral("PluginInstallCancelButton"), &cancelSeen);
        dialog.promptInstall(examplePluginBundle());
        QTRY_VERIFY(cancelSeen);
        QCoreApplication::processEvents();
        QVERIFY(!env.manager.hasPlugin(QStringLiteral("com.example.student-kit")));
        QCOMPARE(env.store.all().size(), 1);

        bool enableSeen = false;
        scheduleModalClick(QStringLiteral("PluginInstallConfirmDialog"),
                           QStringLiteral("PluginInstallEnableButton"), &enableSeen);
        dialog.promptInstall(examplePluginBundle());
        QTRY_VERIFY(enableSeen);
        QTRY_VERIFY(env.manager.hasPlugin(QStringLiteral("com.example.student-kit")));
        PluginEntry entry;
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Enabled);
        QCOMPARE(env.store.all().size(), 3);
        QString localContent;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("复习提纲"),
                                 &localContent));
        QCOMPARE(localContent, QStringLiteral("本地模板内容"));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"),
                                 QStringLiteral("复习提纲 (2)")));
        QCOMPARE(env.manager.enabledCommands().size(), 2);
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        QVERIFY(statusLabel != nullptr);
        QVERIFY(statusLabel->text().contains(QStringLiteral("已安装插件")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("重命名 1")));
        auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
        QVERIFY(toggle && toggle->isChecked());
    }

    // 5) 与内置插件同 ID 的安装被拒绝并展示错误
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        QVERIFY(copyDirRecursive(examplePluginDir(), env.builtinDir + QStringLiteral("/student-kit")));
        env.manager.scan();
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QString error;
        const PluginInstallResult result =
            dialog.installFromPath(examplePluginBundle(), false, true,
                                   TemplateImportConflictPolicy::Rename, &error);
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains(QStringLiteral("内置")));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        QVERIFY(statusLabel && statusLabel->text().contains(QStringLiteral("安装失败")));
        QVERIFY(!QFileInfo::exists(env.userDir + QStringLiteral("/com.example.student-kit")));
    }
}

void TestExtensionUi::pluginDialogEnableDisableAndPolicies()
{
    // 1) Skip 策略启用 -> 禁用保留模板 -> 注入确认框的开关启用/停用 -> Overwrite 确认框
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();

        QString error;
        PluginInstallResult install =
            dialog.installFromPath(examplePluginBundle(), false, true,
                                   TemplateImportConflictPolicy::Rename, &error);
        QVERIFY2(install.ok, qPrintable(install.error));

        SnippetTemplate localConflict;
        localConflict.category = QStringLiteral("学习");
        localConflict.name = QStringLiteral("复习提纲");
        localConflict.content = QStringLiteral("本地旧内容");
        QVERIFY2(env.store.add(&localConflict, &error), qPrintable(error));
        QVERIFY(env.store.save());

        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
        auto* list = childOf<QListWidget>(&dialog, QStringLiteral("PluginList"));
        QVERIFY(statusLabel && toggle && list);

        QVERIFY2(dialog.setPluginEnabled(QStringLiteral("com.example.student-kit"), true,
                                         TemplateImportConflictPolicy::Skip, &error),
                 qPrintable(error));
        PluginEntry entry;
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Enabled);
        QVERIFY(toggle->isChecked());
        QCOMPARE(env.manager.enabledCommands().size(), 2);
        QCOMPARE(env.store.all().size(), 2);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("复习提纲"),
                                 &content));
        QCOMPARE(content, QStringLiteral("本地旧内容"));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("读书笔记")));
        QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("学习"),
                                  QStringLiteral("复习提纲 (2)")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("已启用插件")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("跳过 1")));
        QCOMPARE(list->item(0)->data(ExtensionCardRole::Badge).toString(), QStringLiteral("已启用"));

        // 停用：命令撤销、模板保留
        QVERIFY2(dialog.setPluginEnabled(QStringLiteral("com.example.student-kit"), false,
                                         TemplateImportConflictPolicy::Rename, &error),
                 qPrintable(error));
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Disabled);
        QVERIFY(!toggle->isChecked());
        QVERIFY(env.manager.enabledCommands().isEmpty());
        QCOMPARE(env.store.all().size(), 2);
        QVERIFY(statusLabel->text().contains(QStringLiteral("已停用插件")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("保留")));

        // 模态启用确认框：默认重命名并可切换为覆盖（需勾选确认）
        const PluginPackagePreview enablePreview =
            dialog.previewInstall(entry.sourcePath);
        QVERIFY(enablePreview.ok);
        QVERIFY(enablePreview.conflictingTemplateCount >= 1);
        PluginEnableConfirmDialog enableDialog(entry, enablePreview);
        enableDialog.show();
        QTRY_VERIFY(enableDialog.isVisible());
        QCoreApplication::processEvents();
        auto* enableCombo = childOf<QComboBox>(&enableDialog, QStringLiteral("PluginEnablePolicyCombo"));
        auto* enableConfirm = childOf<QCheckBox>(&enableDialog,
                                                 QStringLiteral("PluginEnableOverwriteConfirm"));
        auto* enableOk = childOf<QPushButton>(&enableDialog,
                                             QStringLiteral("PluginEnableConfirmButton"));
        auto* enableCancel = childOf<QPushButton>(&enableDialog,
                                                 QStringLiteral("PluginEnableCancelButton"));
        QVERIFY(enableCombo && enableConfirm && enableOk && enableCancel);
        QVERIFY(enableDialog.conflictPolicy() == TemplateImportConflictPolicy::Rename);
        QVERIFY(enableOk->isEnabled());
        QVERIFY(!enableConfirm->isVisible());
        selectComboData(enableCombo, static_cast<int>(TemplateImportConflictPolicy::Overwrite));
        QVERIFY(enableConfirm->isVisible());
        QVERIFY(!enableOk->isEnabled());
        clickButton(enableConfirm);
        QVERIFY(enableOk->isEnabled());
        QVERIFY(enableDialog.conflictPolicy() == TemplateImportConflictPolicy::Overwrite);
        clickButton(enableCancel);
        QTRY_VERIFY(!enableDialog.isVisible());
        QCOMPARE(enableDialog.result(), int(QDialog::Rejected));

        // 同一会话已确认过权限：开关再次启用无需弹框，随后通过开关停用
        clickButton(toggle);
        QTRY_VERIFY(toggle->isChecked());
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Enabled);
        QVERIFY(statusLabel->text().contains(QStringLiteral("已启用插件")));
        clickButton(toggle);
        QTRY_VERIFY(!toggle->isChecked());
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Disabled);
        QVERIFY(env.manager.enabledCommands().isEmpty());
        QCOMPARE(env.store.all().size(), 2);
    }

    // 1b) 首次通过详情开关启用用户插件：弹出确认框并确认
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();
        QString error;
        QVERIFY2(dialog.installFromPath(examplePluginBundle(), false, true,
                                        TemplateImportConflictPolicy::Rename, &error).ok,
                 qPrintable(error));
        auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        QVERIFY(toggle && statusLabel);
        QVERIFY(!toggle->isChecked());
        bool confirmSeen = false;
        scheduleModalClick(QStringLiteral("PluginEnableConfirmDialog"),
                           QStringLiteral("PluginEnableConfirmButton"), &confirmSeen);
        clickButton(toggle);
        QTRY_VERIFY(confirmSeen);
        QTRY_VERIFY(toggle->isChecked());
        PluginEntry entry;
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Enabled);
        QVERIFY(statusLabel->text().contains(QStringLiteral("已启用插件")));
        QCOMPARE(env.store.all().size(), 2);
        QCOMPARE(env.manager.enabledCommands().size(), 2);

        // 停用路径走开关（无需确认）
        clickButton(toggle);
        QTRY_VERIFY(!toggle->isChecked());
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QVERIFY(entry.status == PluginStatus::Disabled);
        QVERIFY(env.manager.enabledCommands().isEmpty());
        QCOMPARE(env.store.all().size(), 2);
    }

    // 2) Overwrite 策略功能路径（直接调用公开 helper）
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());

        QString error;
        PluginInstallResult install =
            dialog.installFromPath(examplePluginBundle(), false, true,
                                   TemplateImportConflictPolicy::Rename, &error);
        QVERIFY2(install.ok, qPrintable(install.error));

        SnippetTemplate localConflict;
        localConflict.category = QStringLiteral("学习");
        localConflict.name = QStringLiteral("复习提纲");
        localConflict.content = QStringLiteral("本地旧内容");
        QVERIFY2(env.store.add(&localConflict, &error), qPrintable(error));
        QVERIFY(env.store.save());

        QVERIFY2(dialog.setPluginEnabled(QStringLiteral("com.example.student-kit"), true,
                                         TemplateImportConflictPolicy::Overwrite, &error),
                 qPrintable(error));
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("复习提纲"),
                                 &content));
        QVERIFY(content.contains(QStringLiteral("复习提纲")));
        QVERIFY(content != QStringLiteral("本地旧内容"));
        QCOMPARE(env.store.all().size(), 2);
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        QVERIFY(statusLabel && statusLabel->text().contains(QStringLiteral("覆盖 1")));
    }

    // 3) 策略禁用插件：详情开关禁用并提示
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        QVERIFY(writePluginVariant(
            env.userDir + QStringLiteral("/policy-kit"),
            QJsonObject{{QStringLiteral("id"), QStringLiteral("com.example.policy-kit")},
                        {QStringLiteral("name"), QStringLiteral("策略禁用插件")}}));
        env.manager.scan();
        QString error;
        QVERIFY2(env.manager.addDisabledId(QStringLiteral("com.example.policy-kit"), &error),
                 qPrintable(error));
        env.manager.scan();

        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();
        QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.policy-kit")));
        auto* toggle = childOf<ExtensionCheckBox>(&dialog, QStringLiteral("PluginEnabledToggle"));
        auto* errorBanner = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailError"));
        auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailBadge"));
        QVERIFY(toggle && errorBanner && detailBadge);
        QCOMPARE(detailBadge->text(), QStringLiteral("已停用"));
        QVERIFY(!toggle->isEnabled());
        QVERIFY(toggle->toolTip().contains(QStringLiteral("策略禁用")));
        QVERIFY(errorBanner->isVisible());
        QVERIFY(errorBanner->text().contains(QStringLiteral("策略状态")));
    }
}

void TestExtensionUi::pluginDialogUninstallProtection()
{
    // 1) 确认框默认不移除模板、默认按钮为取消
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QString error;
        QVERIFY2(dialog.installFromPath(examplePluginBundle(), true, true,
                                        TemplateImportConflictPolicy::Rename, &error).ok,
                 qPrintable(error));
        PluginEntry entry;
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));

        PluginUninstallConfirmDialog confirm(entry, 2);
        confirm.show();
        QTRY_VERIFY(confirm.isVisible());
        QCoreApplication::processEvents();
        auto* removeBox = childOf<QCheckBox>(&confirm,
                                             QStringLiteral("PluginUninstallRemoveTemplates"));
        auto* cancelButton = childOf<QPushButton>(&confirm,
                                                  QStringLiteral("PluginUninstallCancelButton"));
        auto* confirmButton = childOf<QPushButton>(&confirm,
                                                   QStringLiteral("PluginUninstallConfirmButton"));
        QVERIFY(removeBox && cancelButton && confirmButton);
        QVERIFY(removeBox->isVisible());
        QVERIFY(!removeBox->isChecked());
        QVERIFY(!confirm.removeTemplates());
        QVERIFY(cancelButton->isDefault());
        QVERIFY(!confirmButton->isDefault());
        clickButton(cancelButton);
        QTRY_VERIFY(!confirm.isVisible());
        QCOMPARE(confirm.result(), int(QDialog::Rejected));

        PluginUninstallConfirmDialog confirmWithTemplates(entry, 2);
        confirmWithTemplates.show();
        QTRY_VERIFY(confirmWithTemplates.isVisible());
        QCoreApplication::processEvents();
        auto* removeBox2 = childOf<QCheckBox>(&confirmWithTemplates,
                                              QStringLiteral("PluginUninstallRemoveTemplates"));
        auto* confirmButton2 = childOf<QPushButton>(&confirmWithTemplates,
                                                    QStringLiteral("PluginUninstallConfirmButton"));
        QVERIFY(removeBox2 && confirmButton2);
        clickButton(removeBox2);
        QVERIFY(confirmWithTemplates.removeTemplates());
        clickButton(confirmButton2);
        QTRY_VERIFY(!confirmWithTemplates.isVisible());
        QCOMPARE(confirmWithTemplates.result(), int(QDialog::Accepted));

        // UI 卸载按钮打开模态确认框：取消后插件与模板保持不变
        auto* uninstallButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginUninstallButton"));
        QVERIFY(uninstallButton && uninstallButton->isEnabled());
        bool seen = false;
        scheduleModalClick(QStringLiteral("PluginUninstallConfirmDialog"),
                           QStringLiteral("PluginUninstallCancelButton"), &seen);
        clickButton(uninstallButton);
        QTRY_VERIFY(seen);
        QTRY_VERIFY(QApplication::activeModalWidget() == nullptr);
        QVERIFY(env.manager.plugin(QStringLiteral("com.example.student-kit"), &entry));
        QCOMPARE(env.store.all().size(), 2);

        // 修改一条模板，卸载时勾选移除未修改模板：保留已修改项
        QVERIFY(modifyStoredTemplate(&env.store, QStringLiteral("学习"),
                                     QStringLiteral("复习提纲"),
                                     QStringLiteral("用户本地修改内容")));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        auto* list = childOf<QListWidget>(&dialog, QStringLiteral("PluginList"));
        QVERIFY(statusLabel && list);
        int removed = -1;
        int kept = -1;
        QVERIFY2(dialog.uninstallPluginById(QStringLiteral("com.example.student-kit"), true,
                                            &error, &removed, &kept),
                 qPrintable(error));
        QCOMPARE(removed, 1);
        QCOMPARE(kept, 1);
        QVERIFY(!env.manager.hasPlugin(QStringLiteral("com.example.student-kit")));
        QVERIFY(!QFileInfo::exists(env.userDir + QStringLiteral("/com.example.student-kit")));
        QCOMPARE(env.store.all().size(), 1);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学习"), QStringLiteral("复习提纲"),
                                 &content));
        QCOMPARE(content, QStringLiteral("用户本地修改内容"));
        QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("学习"),
                                  QStringLiteral("读书笔记")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("已卸载插件")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("移除 1")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("保留 1")));
        QCOMPARE(list->count(), 0);
    }

    // 2) 不勾选移除模板：模板全部保留
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QString error;
        QVERIFY2(dialog.installFromPath(examplePluginBundle(), true, true,
                                        TemplateImportConflictPolicy::Rename, &error).ok,
                 qPrintable(error));
        QCOMPARE(env.store.all().size(), 2);
        int removed = -1;
        int kept = -1;
        QVERIFY2(dialog.uninstallPluginById(QStringLiteral("com.example.student-kit"), false,
                                            &error, &removed, &kept),
                 qPrintable(error));
        QCOMPARE(removed, 0);
        QCOMPARE(kept, 0);
        QCOMPARE(env.store.all().size(), 2);
        QVERIFY(!env.manager.hasPlugin(QStringLiteral("com.example.student-kit")));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("PluginStatusLabel"));
        QVERIFY(statusLabel && statusLabel->text().contains(QStringLiteral("已卸载插件")));
    }

    // 3) 内置插件不可卸载
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        QVERIFY(copyDirRecursive(examplePluginDir(), env.builtinDir + QStringLiteral("/student-kit")));
        env.manager.scan();
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();
        auto* uninstallButton = childOf<QPushButton>(&dialog, QStringLiteral("PluginUninstallButton"));
        QVERIFY(uninstallButton != nullptr);
        QVERIFY(!uninstallButton->isEnabled());
        QVERIFY(uninstallButton->toolTip().contains(QStringLiteral("内置插件不可卸载")));
        QString error;
        QVERIFY(!dialog.uninstallPluginById(QStringLiteral("com.example.student-kit"), false,
                                            &error));
        QVERIFY(error.contains(QStringLiteral("内置")));
        QVERIFY(env.manager.hasPlugin(QStringLiteral("com.example.student-kit")));
    }
}

void TestExtensionUi::marketDialogEmptyAndLocalDirectory()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    TemplateMarketDialog dialog(&env.market);
    QCOMPARE(dialog.objectName(), QStringLiteral("TemplateMarketDialog"));
    QCOMPARE(dialog.size(), QSize(960, 600));
    QCOMPARE(dialog.minimumSize(), QSize(720, 480));
    QCOMPARE(dialog.market(), &env.market);

    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("MarketPackageList"));
    auto* stack = childOf<QStackedWidget>(&dialog, QStringLiteral("MarketListStack"));
    auto* onboarding = childOf<QWidget>(&dialog, QStringLiteral("MarketEmptyOnboarding"));
    auto* emptySource = childOf<QWidget>(&dialog, QStringLiteral("MarketEmptySource"));
    auto* emptySourceDesc = childOf<QLabel>(&dialog, QStringLiteral("MarketEmptySourceDesc"));
    auto* emptyFiltered = childOf<QWidget>(&dialog, QStringLiteral("MarketEmptyFiltered"));
    auto* sourceLabel = childOf<ElidedLabel>(&dialog, QStringLiteral("MarketSourceLabel"));
    auto* sourceWarnings = childOf<QLabel>(&dialog, QStringLiteral("MarketSourceWarnings"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    auto* detailStack = childOf<QStackedWidget>(&dialog, QStringLiteral("MarketDetailStack"));
    auto* chooseButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketEmptyChooseFolderButton"));
    auto* indexButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketEmptyImportIndexButton"));
    auto* packageButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketEmptyImportPackageButton"));
    QVERIFY(list && stack && onboarding && emptySource && emptySourceDesc && emptyFiltered);
    QVERIFY(sourceLabel && sourceWarnings && statusLabel && detailStack);
    QVERIFY(chooseButton && indexButton && packageButton);

    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    QCOMPARE(stack->currentIndex(), 1);
    QVERIFY(onboarding->isVisible());
    QCOMPARE(detailStack->currentIndex(), 0);
    QVERIFY(sourceLabel->fullText().contains(QStringLiteral("尚未选择来源")));
    QVERIFY(!chooseButton->accessibleName().isEmpty());
    QVERIFY(!indexButton->accessibleName().isEmpty());
    QVERIFY(!packageButton->accessibleName().isEmpty());
    saveShot(&dialog, QStringLiteral("market_onboarding_light"));

    // 本地目录：有效包 + 坏包跳过提示
    const QString localDir = env.temp.filePath(QStringLiteral("local-market"));
    QVERIFY(QDir().mkpath(localDir));
    QVERIFY(copyFileTo(exampleAcademicPackage(), localDir + QStringLiteral("/academic.qingmo-template")));
    QVERIFY(writeFileData(localDir + QStringLiteral("/broken.qingmo-template"),
                          QByteArrayLiteral("{ not a share package")));
    QString error;
    QVERIFY2(dialog.loadLocalDirectory(localDir, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(env.market.sourceKind() == MarketSourceKind::LocalDirectory);
    QCOMPARE(env.market.items().size(), 1);
    QCOMPARE(list->count(), 1);
    QCOMPARE(stack->currentIndex(), 0);
    QVERIFY(sourceLabel->fullText().contains(QStringLiteral("本地文件夹")));
    QVERIFY(sourceLabel->fullText().contains(QStringLiteral("local-market")));
    QVERIFY(sourceWarnings->isVisible());
    QVERIFY(sourceWarnings->text().contains(QStringLiteral("已跳过 1 个无效包")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已加载本地文件夹")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已跳过 1 个无效包")));

    auto* detailTitle = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailTitle"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailStatusBadge"));
    auto* detailMeta = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailMeta"));
    auto* detailLicense = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailLicenseWarning"));
    auto* previewText = childOf<QPlainTextEdit>(&dialog, QStringLiteral("MarketPreviewText"));
    auto* templateList = childOf<QListWidget>(&dialog, QStringLiteral("MarketTemplateList"));
    auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
    auto* removeButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketRemoveButton"));
    QVERIFY(detailTitle && detailBadge && detailMeta && detailLicense && previewText);
    QVERIFY(templateList && primaryButton && removeButton);

    QCOMPARE(detailStack->currentIndex(), 1);
    QCOMPARE(detailBadge->text(), QStringLiteral("未安装"));
    QCOMPARE(detailTitle->text(), QStringLiteral("academic"));
    QVERIFY(detailMeta->text().contains(QStringLiteral("未声明")));
    QVERIFY(detailMeta->text().contains(QStringLiteral("—")));
    QVERIFY(detailLicense->isVisible());
    QVERIFY(detailLicense->text().contains(QStringLiteral("许可")));
    QVERIFY(previewText->isReadOnly());
    QVERIFY(previewText->toPlainText().contains(QStringLiteral("开题报告提纲")));
    QVERIFY(templateList->isVisible());
    QCOMPARE(templateList->count(), 2);
    QCOMPARE(primaryButton->text(), QStringLiteral("安装"));
    QVERIFY(primaryButton->isEnabled());
    QVERIFY(!removeButton->isVisible());
    QCOMPARE(list->item(0)->data(ExtensionCardRole::Badge).toString(), QStringLiteral("未安装"));

    // 空目录空态
    const QString emptyDir = env.temp.filePath(QStringLiteral("empty-market"));
    QVERIFY(QDir().mkpath(emptyDir));
    QVERIFY2(dialog.loadLocalDirectory(emptyDir, &error), qPrintable(error));
    QCOMPARE(env.market.items().size(), 0);
    QCOMPARE(list->count(), 0);
    QCOMPARE(stack->currentIndex(), 2);
    QVERIFY(emptySource->isVisible());
    QVERIFY(emptySourceDesc->text().contains(QStringLiteral("此文件夹中没有 .qingmo-template 文件")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已加载本地文件夹")));

    // 刷新空目录仍为空态
    dialog.refresh();
    QCoreApplication::processEvents();
    QCOMPARE(stack->currentIndex(), 2);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已刷新来源")));

    // 空索引空态
    const QString emptyIndex = env.temp.filePath(QStringLiteral("empty-index.json"));
    QVERIFY(writeMarketIndexFile(emptyIndex, QStringLiteral("空集市"), QJsonArray()));
    QVERIFY2(dialog.importIndexFile(emptyIndex, &error), qPrintable(error));
    QCOMPARE(env.market.items().size(), 0);
    QCOMPARE(stack->currentIndex(), 2);
    QVERIFY(emptySourceDesc->text().contains(QStringLiteral("索引中没有可显示的模板包")));
    QVERIFY(sourceLabel->fullText().contains(QStringLiteral("空集市")));

    // 不存在的目录：错误横幅 + 重试保留原来源
    const QString badDir = env.temp.filePath(QStringLiteral("no-such-dir"));
    QVERIFY(!dialog.loadLocalDirectory(badDir, &error));
    QVERIFY(!error.isEmpty());
    auto* errorBar = childOf<QWidget>(&dialog, QStringLiteral("MarketErrorBar"));
    auto* errorBanner = childOf<QLabel>(&dialog, QStringLiteral("MarketErrorBanner"));
    auto* retryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketRetryButton"));
    QVERIFY(errorBar && errorBanner && retryButton);
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("加载本地文件夹失败")));
    QVERIFY(retryButton->isVisible());
    QVERIFY(env.market.sourceKind() == MarketSourceKind::IndexFile);
    QCOMPARE(env.market.sourceName(), QStringLiteral("空集市"));
}

void TestExtensionUi::marketDialogIndexSearchAndDetail()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    const QByteArray packageBytes = readFileData(exampleAcademicPackage());
    const QString marketDir = env.temp.filePath(QStringLiteral("market-index"));
    const QString relA = QStringLiteral("packages/academic.qingmo-template");
    const QString relB = QStringLiteral("packages/notes.qingmo-template");
    QVERIFY(writeFileData(marketDir + QLatin1Char('/') + relA, packageBytes));
    QVERIFY(writeFileData(marketDir + QLatin1Char('/') + relB, packageBytes));
    QJsonArray items;
    items.append(makeMarketItemObject(QStringLiteral("com.example.academic"),
                                      QStringLiteral("学术写作模板包"), QStringLiteral("1.2.0"),
                                      QStringLiteral("Example Author"), QStringLiteral("MIT"),
                                      QStringLiteral("学术"), {QStringLiteral("论文"), QStringLiteral("引用")},
                                      QStringLiteral("开题、论文提纲与文献综述模板。"), relA,
                                      packageBytes, true, QStringLiteral("# 预览\n开题报告结构与检查清单……"),
                                      true, 1200));
    items.append(makeMarketItemObject(QStringLiteral("com.example.notes"),
                                      QStringLiteral("笔记整理包"), QStringLiteral("1.0.0"),
                                      QStringLiteral("Note Author"), QStringLiteral("CC0-1.0"),
                                      QStringLiteral("笔记"), {QStringLiteral("笔记"), QStringLiteral("整理")},
                                      QStringLiteral("日常笔记与复盘模板。"), relB,
                                      packageBytes, true, QString()));
    const QString indexPath = marketDir + QStringLiteral("/index.json");
    QVERIFY(writeMarketIndexFile(indexPath, QStringLiteral("双条目测试集市"), items));

    TemplateMarketDialog dialog(&env.market);
    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("MarketPackageList"));
    auto* stack = childOf<QStackedWidget>(&dialog, QStringLiteral("MarketListStack"));
    auto* search = childOf<QLineEdit>(&dialog, QStringLiteral("MarketSearch"));
    auto* category = childOf<QComboBox>(&dialog, QStringLiteral("MarketCategoryFilter"));
    auto* state = childOf<QComboBox>(&dialog, QStringLiteral("MarketStateFilter"));
    auto* sourceLabel = childOf<ElidedLabel>(&dialog, QStringLiteral("MarketSourceLabel"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    auto* detailTitle = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailTitle"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailStatusBadge"));
    auto* detailMeta = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailMeta"));
    auto* detailSummary = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailSummary"));
    auto* conflictSummary = childOf<QLabel>(&dialog, QStringLiteral("MarketConflictSummary"));
    auto* conflictRow = childOf<QWidget>(&dialog, QStringLiteral("MarketConflictRow"));
    auto* conflictCombo = childOf<QComboBox>(&dialog, QStringLiteral("MarketConflictPolicy"));
    auto* templateList = childOf<QListWidget>(&dialog, QStringLiteral("MarketTemplateList"));
    auto* previewText = childOf<QPlainTextEdit>(&dialog, QStringLiteral("MarketPreviewText"));
    auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
    auto* removeButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketRemoveButton"));
    auto* installedInfo = childOf<QLabel>(&dialog, QStringLiteral("MarketInstalledInfo"));
    auto* emptyFiltered = childOf<QWidget>(&dialog, QStringLiteral("MarketEmptyFiltered"));
    auto* clearButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketEmptyClearButton"));
    QVERIFY(list && stack && search && category && state && sourceLabel && statusLabel);
    QVERIFY(detailTitle && detailBadge && detailMeta && detailSummary && conflictSummary);
    QVERIFY(conflictRow && conflictCombo && templateList && previewText);
    QVERIFY(primaryButton && removeButton && installedInfo && emptyFiltered && clearButton);

    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    QString error;
    QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
    QCOMPARE(env.market.items().size(), 2);
    QCOMPARE(list->count(), 2);
    QVERIFY(sourceLabel->fullText().contains(QStringLiteral("双条目测试集市")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已导入市场索引")));
    QVERIFY(category->findData(QStringLiteral("学术")) >= 0);
    QVERIFY(category->findData(QStringLiteral("笔记")) >= 0);

    // 详情与纯文本预览
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
    QCoreApplication::processEvents();
    QCOMPARE(detailTitle->text(), QStringLiteral("学术写作模板包"));
    QCOMPARE(detailBadge->text(), QStringLiteral("未安装"));
    QVERIFY(detailMeta->text().contains(QStringLiteral("Example Author")));
    QVERIFY(detailMeta->text().contains(QStringLiteral("1.2.0")));
    QVERIFY(detailMeta->text().contains(QStringLiteral("MIT")));
    QCOMPARE(detailSummary->text(), QStringLiteral("开题、论文提纲与文献综述模板。"));
    QCOMPARE(templateList->count(), 2);
    QVERIFY(templateList->isVisible());
    QVERIFY(previewText->isReadOnly());
    QVERIFY(!previewText->isUndoRedoEnabled());
    QCOMPARE(previewText->tabChangesFocus(), true);
    QVERIFY(previewText->toPlainText().contains(QStringLiteral("# 开题报告提纲")));
    templateList->setCurrentRow(1);
    QCoreApplication::processEvents();
    QVERIFY(previewText->toPlainText().contains(QStringLiteral("# 文献综述")));
    QVERIFY(conflictSummary->text().contains(QStringLiteral("可新增 2 条")));
    QVERIFY(conflictSummary->text().contains(QStringLiteral("冲突 0 条")));
    QVERIFY(!conflictRow->isVisible());
    QVERIFY(conflictCombo->findData(static_cast<int>(TemplateImportConflictPolicy::Rename)) >= 0);
    QVERIFY(dialog.conflictPolicy() == TemplateImportConflictPolicy::Rename);
    QCOMPARE(primaryButton->text(), QStringLiteral("安装"));
    QVERIFY(primaryButton->isEnabled());
    QVERIFY(!removeButton->isVisible());
    QVERIFY(!installedInfo->isVisible());

    // 无预览字段条目回退首条模板正文
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.notes")));
    QCoreApplication::processEvents();
    QCOMPARE(detailTitle->text(), QStringLiteral("笔记整理包"));
    QVERIFY(previewText->toPlainText().contains(QStringLiteral("# 开题报告提纲")));

    // 搜索：标题/标签/作者/分类，不区分大小写
    search->setText(QStringLiteral("论文"));
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("com.example.academic"));
    search->setText(QStringLiteral("NOTE AUTHOR"));
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("com.example.notes"));
    search->setText(QStringLiteral("整理"));
    QCOMPARE(list->count(), 1);
    search->setText(QStringLiteral("zzzz-no-match"));
    QCOMPARE(list->count(), 0);
    QCOMPARE(stack->currentIndex(), 3);
    QVERIFY(emptyFiltered->isVisible());
    clickButton(clearButton);
    QCOMPARE(search->text(), QString());
    QCOMPARE(list->count(), 2);

    // 分类筛选
    selectComboData(category, QStringLiteral("学术"));
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("com.example.academic"));
    selectComboData(category, QStringLiteral("笔记"));
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("com.example.notes"));
    selectComboData(category, QString());
    QCOMPARE(list->count(), 2);

    // 状态筛选：安装前
    selectComboData(state, 3);
    QCOMPARE(list->count(), 0);
    QCOMPARE(stack->currentIndex(), 3);
    selectComboData(state, 1);
    QCOMPARE(list->count(), 2);
    selectComboData(state, 2);
    QCOMPARE(list->count(), 0);
    selectComboData(state, 0);
    QCOMPARE(list->count(), 2);

    // 点击主按钮安装学术包
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
    QCoreApplication::processEvents();
    clickButton(primaryButton);
    QTRY_COMPARE(env.store.all().size(), 2);
    MarketItem item;
    QVERIFY(env.market.item(QStringLiteral("com.example.academic"), &item));
    QVERIFY(item.installed);
    QVERIFY(!item.updateAvailable);
    QCOMPARE(primaryButton->text(), QStringLiteral("已安装"));
    QVERIFY(!primaryButton->isEnabled());
    QVERIFY(removeButton->isVisible());
    QVERIFY(removeButton->isEnabled());
    QVERIFY(installedInfo->isVisible());
    QVERIFY(installedInfo->text().contains(QStringLiteral("已安装版本 1.2.0")));
    QVERIFY(installedInfo->text().contains(QStringLiteral("已是最新")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已安装")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("新增 2 条")));
    QCOMPARE(detailBadge->text(), QStringLiteral("已安装"));
    QListWidgetItem* installedItem =
        findListItemById(list, QStringLiteral("com.example.academic"));
    QVERIFY(installedItem != nullptr);
    QCOMPARE(installedItem->data(ExtensionCardRole::Badge).toString(), QStringLiteral("已安装"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲")));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("文献综述提纲")));

    // 安装后状态筛选
    selectComboData(state, 3);
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("com.example.academic"));
    selectComboData(state, 1);
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("com.example.notes"));
    selectComboData(state, 2);
    QCOMPARE(list->count(), 0);
    selectComboData(state, 0);
    QCOMPARE(list->count(), 2);
}

void TestExtensionUi::marketDialogConflictPolicies()
{
    // 1) Rename 默认策略：不覆盖本地同名模板，新模板重命名导入
    {
        MarketUiEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate local;
        local.category = QStringLiteral("学术");
        local.name = QStringLiteral("开题报告提纲");
        local.content = QStringLiteral("本地保护内容");
        QString error;
        QVERIFY2(env.store.add(&local, &error), qPrintable(error));
        QVERIFY(env.store.save());
        const QString indexPath = prepareSingleAcademicMarket(env.root);
        TemplateMarketDialog dialog(&env.market);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();
        QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
        QCoreApplication::processEvents();

        auto* conflictSummary = childOf<QLabel>(&dialog, QStringLiteral("MarketConflictSummary"));
        auto* conflictRow = childOf<QWidget>(&dialog, QStringLiteral("MarketConflictRow"));
        auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
        QVERIFY(conflictSummary && conflictRow && primaryButton && statusLabel);
        QVERIFY(conflictRow->isVisible());
        QVERIFY(conflictSummary->text().contains(QStringLiteral("可新增 1 条")));
        QVERIFY(conflictSummary->text().contains(QStringLiteral("冲突 1 条")));
        QVERIFY(conflictSummary->text().contains(QStringLiteral("受保护")));
        QVERIFY(conflictSummary->text().contains(QStringLiteral("学术 / 开题报告提纲")));
        QVERIFY(dialog.conflictPolicy() == TemplateImportConflictPolicy::Rename);
        clickButton(primaryButton);
        QTRY_COMPARE(env.store.all().size(), 3);
        MarketItem item;
        QVERIFY(env.market.item(QStringLiteral("com.example.academic"), &item));
        QVERIFY(item.installed);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"), &content));
        QCOMPARE(content, QStringLiteral("本地保护内容"));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲 (2)")));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("文献综述提纲")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("重命名 1")));
    }

    // 2) Skip 策略：跳过冲突、保留本地模板
    {
        MarketUiEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate local;
        local.category = QStringLiteral("学术");
        local.name = QStringLiteral("开题报告提纲");
        local.content = QStringLiteral("本地保护内容");
        QString error;
        QVERIFY2(env.store.add(&local, &error), qPrintable(error));
        QVERIFY(env.store.save());
        const QString indexPath = prepareSingleAcademicMarket(env.root);
        TemplateMarketDialog dialog(&env.market);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();
        QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
        QCoreApplication::processEvents();

        auto* conflictCombo = childOf<QComboBox>(&dialog, QStringLiteral("MarketConflictPolicy"));
        auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
        QVERIFY(conflictCombo && primaryButton && statusLabel);
        QVERIFY(conflictCombo->isVisible());
        dialog.setConflictPolicy(TemplateImportConflictPolicy::Skip);
        QCoreApplication::processEvents();
        QVERIFY(dialog.conflictPolicy() == TemplateImportConflictPolicy::Skip);
        clickButton(primaryButton);
        QTRY_COMPARE(env.store.all().size(), 2);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"), &content));
        QCOMPARE(content, QStringLiteral("本地保护内容"));
        QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("学术"),
                                  QStringLiteral("开题报告提纲 (2)")));
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("文献综述提纲")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("跳过 1")));
    }

    // 3) Overwrite 策略：需二次确认，取消不写入，确认后覆盖
    {
        MarketUiEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate local;
        local.category = QStringLiteral("学术");
        local.name = QStringLiteral("开题报告提纲");
        local.content = QStringLiteral("本地保护内容");
        QString error;
        QVERIFY2(env.store.add(&local, &error), qPrintable(error));
        QVERIFY(env.store.save());
        const QString indexPath = prepareSingleAcademicMarket(env.root);
        TemplateMarketDialog dialog(&env.market);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        QCoreApplication::processEvents();
        QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
        QCoreApplication::processEvents();

        auto* conflictCombo = childOf<QComboBox>(&dialog, QStringLiteral("MarketConflictPolicy"));
        auto* overwriteWarning = childOf<QLabel>(&dialog, QStringLiteral("MarketOverwriteWarning"));
        auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
        auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
        QVERIFY(conflictCombo && primaryButton && statusLabel);
        dialog.setConflictPolicy(TemplateImportConflictPolicy::Overwrite);
        QCoreApplication::processEvents();
        QVERIFY(dialog.conflictPolicy() == TemplateImportConflictPolicy::Overwrite);
        if (overwriteWarning) {
            QVERIFY(overwriteWarning->isVisible());
        }

        int calls = 0;
        MarketConflictSummary lastSummary;
        bool allow = false;
        dialog.setOverwriteConfirmHandler(
            [&calls, &lastSummary, &allow](const MarketItem&, const MarketConflictSummary& summary) {
                ++calls;
                lastSummary = summary;
                return allow;
            });
        clickButton(primaryButton);
        QTRY_COMPARE(calls, 1);
        QCOMPARE(lastSummary.conflicts, 1);
        QVERIFY(lastSummary.conflictNames.contains(QStringLiteral("学术 / 开题报告提纲")));
        MarketItem item;
        QVERIFY(env.market.item(QStringLiteral("com.example.academic"), &item));
        QVERIFY(!item.installed);
        QString content;
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"), &content));
        QCOMPARE(content, QStringLiteral("本地保护内容"));
        QVERIFY(statusLabel->text().contains(QStringLiteral("已取消覆盖操作")));

        allow = true;
        clickButton(primaryButton);
        QTRY_COMPARE(calls, 2);
        QTRY_COMPARE(env.store.all().size(), 2);
        QVERIFY(env.market.item(QStringLiteral("com.example.academic"), &item));
        QVERIFY(item.installed);
        QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"), &content));
        QVERIFY(content.contains(QStringLiteral("# 开题报告提纲")));
        QVERIFY(content != QStringLiteral("本地保护内容"));
        QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("学术"),
                                  QStringLiteral("开题报告提纲 (2)")));
        QVERIFY(statusLabel->text().contains(QStringLiteral("覆盖 1")));
    }
}

void TestExtensionUi::marketDialogImportTemplatePackage()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    TemplateMarketDialog dialog(&env.market);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    QVERIFY(statusLabel != nullptr);

    QString error;
    QVERIFY2(dialog.importTemplatePackageFile(exampleAcademicPackage(),
                                              TemplateImportConflictPolicy::Rename, false, &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(env.store.all().size(), 2);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已导入模板包")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("新增 2 条")));
    saveShot(&dialog, QStringLiteral("market_after_import_light"));

    // 再次导入同名：Rename 追加序号
    QVERIFY2(dialog.importTemplatePackageFile(exampleAcademicPackage(),
                                              TemplateImportConflictPolicy::Rename, false, &error),
             qPrintable(error));
    QCOMPARE(env.store.all().size(), 4);
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲 (2)")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("重命名 2")));

    // Overwrite 未显式确认被拒绝
    QVERIFY(modifyStoredTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"),
                                 QStringLiteral("本地改写内容")));
    QVERIFY(!dialog.importTemplatePackageFile(exampleAcademicPackage(),
                                              TemplateImportConflictPolicy::Overwrite, false,
                                              &error));
    QVERIFY(error.contains(QStringLiteral("显式确认")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("导入模板包失败")));
    QString content;
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲"), &content));
    QCOMPARE(content, QStringLiteral("本地改写内容"));

    // Overwrite + confirmOverwrite=true 生效
    QVERIFY2(dialog.importTemplatePackageFile(exampleAcademicPackage(),
                                              TemplateImportConflictPolicy::Overwrite, true,
                                              &error),
             qPrintable(error));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲"), &content));
    QVERIFY(content.contains(QStringLiteral("# 开题报告提纲")));
    QVERIFY(content != QStringLiteral("本地改写内容"));
    QCOMPARE(env.store.all().size(), 4);
    QVERIFY(statusLabel->text().contains(QStringLiteral("覆盖 2")));

    // 缺失/无效包返回失败并展示错误
    const QString missingPath = env.temp.filePath(QStringLiteral("missing.qingmo-template"));
    QVERIFY(!dialog.importTemplatePackageFile(missingPath, TemplateImportConflictPolicy::Rename,
                                              false, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(statusLabel->text().contains(QStringLiteral("导入模板包失败")));
    const QString brokenPath = env.temp.filePath(QStringLiteral("broken.qingmo-template"));
    QVERIFY(writeFileData(brokenPath, QByteArrayLiteral("{ not valid share json")));
    QVERIFY(!dialog.importTemplatePackageFile(brokenPath, TemplateImportConflictPolicy::Rename,
                                              false, &error));
    QVERIFY(error.contains(QStringLiteral("解析模板包失败")));
    QCOMPARE(env.store.all().size(), 4);
}

void TestExtensionUi::marketDialogUpdateProtection()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    const QByteArray basePackage = readFileData(exampleAcademicPackage());
    const QString marketDir = env.root + QStringLiteral("/market");
    QVERIFY(QDir().mkpath(marketDir + QStringLiteral("/packages")));
    const QString relV1 = QStringLiteral("packages/academic-v1.qingmo-template");
    QVERIFY(writeFileData(marketDir + QLatin1Char('/') + relV1, basePackage));
    QJsonArray itemsV1;
    itemsV1.append(makeMarketItemObject(QStringLiteral("com.example.academic"),
                                        QStringLiteral("学术写作模板包"), QStringLiteral("1.2.0"),
                                        QStringLiteral("Example Author"), QStringLiteral("MIT"),
                                        QStringLiteral("学术"), {QStringLiteral("论文")},
                                        QStringLiteral("开题、论文提纲与文献综述模板。"), relV1,
                                        basePackage, true, QStringLiteral("# 预览"), true, 1200));
    const QString indexPath = marketDir + QStringLiteral("/index.json");
    QVERIFY(writeMarketIndexFile(indexPath, QStringLiteral("更新测试集市"), itemsV1));

    TemplateMarketDialog dialog(&env.market);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();
    QString error;
    QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
    QCoreApplication::processEvents();
    auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    auto* installedInfo = childOf<QLabel>(&dialog, QStringLiteral("MarketInstalledInfo"));
    auto* conflictSummary = childOf<QLabel>(&dialog, QStringLiteral("MarketConflictSummary"));
    auto* conflictRow = childOf<QWidget>(&dialog, QStringLiteral("MarketConflictRow"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailStatusBadge"));
    QVERIFY(primaryButton && statusLabel && installedInfo && conflictSummary);
    QVERIFY(conflictRow && detailBadge);
    clickButton(primaryButton);
    QTRY_COMPARE(env.store.all().size(), 2);

    // 本地修改一条模板
    QVERIFY(modifyStoredTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"),
                                 QStringLiteral("用户修改开题内容")));

    // 同版本但包哈希变化：内容已变化提示
    const QByteArray sameVersionPackage = modifiedSharePackage(basePackage, QStringLiteral("\n<!-- hash change -->"));
    QVERIFY(!sameVersionPackage.isEmpty());
    const QString relV1b = QStringLiteral("packages/academic-v1b.qingmo-template");
    QVERIFY(writeFileData(marketDir + QLatin1Char('/') + relV1b, sameVersionPackage));
    QJsonArray itemsV1b;
    itemsV1b.append(makeMarketItemObject(QStringLiteral("com.example.academic"),
                                         QStringLiteral("学术写作模板包"), QStringLiteral("1.2.0"),
                                         QStringLiteral("Example Author"), QStringLiteral("MIT"),
                                         QStringLiteral("学术"), {QStringLiteral("论文")},
                                         QStringLiteral("开题、论文提纲与文献综述模板。"), relV1b,
                                         sameVersionPackage, true, QStringLiteral("# 预览"), true, 1200));
    QVERIFY(writeMarketIndexFile(indexPath, QStringLiteral("更新测试集市"), itemsV1b));
    QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
    QCoreApplication::processEvents();
    QCOMPARE(detailBadge->text(), QStringLiteral("可更新"));
    QVERIFY(installedInfo->isVisible());
    QVERIFY(installedInfo->text().contains(QStringLiteral("内容已变化")));
    QCOMPARE(primaryButton->text(), QStringLiteral("更新"));
    QVERIFY(primaryButton->isEnabled());
    QVERIFY(primaryButton->toolTip().contains(QStringLiteral("内容已变化"))
            || primaryButton->toolTip().contains(QStringLiteral("确认")));

    // v1.3.0 更新包：默认 Rename 保护已修改模板，未修改模板原地覆盖
    const QByteArray v2Package = modifiedSharePackage(basePackage, QStringLiteral("\n## v2 更新内容\n"));
    QVERIFY(!v2Package.isEmpty());
    const QString relV2 = QStringLiteral("packages/academic-v2.qingmo-template");
    QVERIFY(writeFileData(marketDir + QLatin1Char('/') + relV2, v2Package));
    QJsonArray itemsV2;
    itemsV2.append(makeMarketItemObject(QStringLiteral("com.example.academic"),
                                        QStringLiteral("学术写作模板包"), QStringLiteral("1.3.0"),
                                        QStringLiteral("Example Author"), QStringLiteral("MIT"),
                                        QStringLiteral("学术"), {QStringLiteral("论文")},
                                        QStringLiteral("开题、论文提纲与文献综述模板。"), relV2,
                                        v2Package, true, QStringLiteral("# 预览"), true, 1200));
    QVERIFY(writeMarketIndexFile(indexPath, QStringLiteral("更新测试集市"), itemsV2));
    QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
    QCoreApplication::processEvents();
    QCOMPARE(detailBadge->text(), QStringLiteral("可更新"));
    QVERIFY(installedInfo->text().contains(QStringLiteral("可更新至 1.3.0")));
    QVERIFY(conflictRow->isVisible());
    QVERIFY(conflictSummary->text().contains(QStringLiteral("冲突 2 条")));
    QVERIFY(conflictSummary->text().contains(QStringLiteral("受保护")));
    QVERIFY(dialog.conflictPolicy() == TemplateImportConflictPolicy::Rename);
    QCOMPARE(primaryButton->text(), QStringLiteral("更新"));
    clickButton(primaryButton);
    QTRY_COMPARE(env.store.all().size(), 3);

    MarketInstalledRecord record;
    QVERIFY(env.market.installedRecord(QStringLiteral("com.example.academic"), &record));
    QCOMPARE(record.version, QStringLiteral("1.3.0"));
    QString content;
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲"), &content));
    QCOMPARE(content, QStringLiteral("用户修改开题内容"));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲 (2)"), &content));
    QVERIFY(content.contains(QStringLiteral("v2 更新内容")));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("文献综述提纲"), &content));
    QVERIFY(content.contains(QStringLiteral("v2 更新内容")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("已更新")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("受保护")));
    MarketItem item;
    QVERIFY(env.market.item(QStringLiteral("com.example.academic"), &item));
    QVERIFY(!item.updateAvailable);
    QCOMPARE(primaryButton->text(), QStringLiteral("已安装"));
    QVERIFY(!primaryButton->isEnabled());
    QVERIFY(installedInfo->text().contains(QStringLiteral("已是最新")));
}

void TestExtensionUi::marketDialogRemoveProtection()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    const QString marketDir = env.temp.filePath(QStringLiteral("copy-market"));
    QVERIFY(copyDirRecursive(exampleMarketDir(), marketDir));
    const QString indexPath = marketDir + QStringLiteral("/offline-market.json");

    TemplateMarketDialog dialog(&env.market);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();
    QString error;
    QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
    QCoreApplication::processEvents();
    auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
    auto* removeButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketRemoveButton"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("MarketPackageList"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailStatusBadge"));
    QVERIFY(primaryButton && removeButton && statusLabel && list && detailBadge);
    clickButton(primaryButton);
    QTRY_COMPARE(env.store.all().size(), 2);
    QVERIFY(removeButton->isVisible());
    QVERIFY(removeButton->isEnabled());

    // 修改一条模板，移除时保留本地修改
    QVERIFY(modifyStoredTemplate(&env.store, QStringLiteral("学术"),
                                 QStringLiteral("开题报告提纲"),
                                 QStringLiteral("本地修改保留内容")));

    int calls = 0;
    QString capturedPackageId;
    int capturedRecordTemplates = -1;
    bool allow = false;
    dialog.setRemoveConfirmHandler(
        [&calls, &capturedPackageId, &capturedRecordTemplates, &allow](
            const MarketItem& item, const MarketInstalledRecord& record) {
            ++calls;
            capturedPackageId = item.id;
            capturedRecordTemplates = record.templates.size();
            return allow;
        });
    clickButton(removeButton);
    QTRY_COMPARE(calls, 1);
    QCOMPARE(capturedPackageId, QStringLiteral("com.example.academic"));
    QCOMPARE(capturedRecordTemplates, 2);
    MarketItem item;
    QVERIFY(env.market.item(QStringLiteral("com.example.academic"), &item));
    QVERIFY(item.installed);
    QCOMPARE(env.store.all().size(), 2);
    QVERIFY(statusLabel->text().contains(QStringLiteral("已取消移除")));

    allow = true;
    clickButton(removeButton);
    QTRY_COMPARE(calls, 2);
    QTRY_VERIFY(!env.market.item(QStringLiteral("com.example.academic"), &item) || !item.installed);
    QVERIFY(!env.market.installedRecord(QStringLiteral("com.example.academic"), nullptr));
    QCOMPARE(env.store.all().size(), 1);
    QString content;
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"),
                             QStringLiteral("开题报告提纲"), &content));
    QCOMPARE(content, QStringLiteral("本地修改保留内容"));
    QVERIFY(!storeHasTemplate(&env.store, QStringLiteral("学术"),
                              QStringLiteral("文献综述提纲")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("删除 1 条模板")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("保留 1 条本地修改")));
    QCOMPARE(detailBadge->text(), QStringLiteral("未安装"));
    QCOMPARE(primaryButton->text(), QStringLiteral("安装"));
    QVERIFY(primaryButton->isEnabled());
    QVERIFY(!removeButton->isVisible());
    QListWidgetItem* itemRow = findListItemById(list, QStringLiteral("com.example.academic"));
    QVERIFY(itemRow != nullptr);
    QCOMPARE(itemRow->data(ExtensionCardRole::Badge).toString(), QStringLiteral("未安装"));
}

void TestExtensionUi::marketDialogErrorStates()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    TemplateMarketDialog dialog(&env.market);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();

    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("MarketPackageList"));
    auto* stack = childOf<QStackedWidget>(&dialog, QStringLiteral("MarketListStack"));
    auto* onboarding = childOf<QWidget>(&dialog, QStringLiteral("MarketEmptyOnboarding"));
    auto* errorBar = childOf<QWidget>(&dialog, QStringLiteral("MarketErrorBar"));
    auto* errorBanner = childOf<QLabel>(&dialog, QStringLiteral("MarketErrorBanner"));
    auto* retryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketRetryButton"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    auto* detailError = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailError"));
    auto* detailBadge = childOf<QLabel>(&dialog, QStringLiteral("MarketDetailStatusBadge"));
    auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
    auto* previewText = childOf<QPlainTextEdit>(&dialog, QStringLiteral("MarketPreviewText"));
    auto* templateList = childOf<QListWidget>(&dialog, QStringLiteral("MarketTemplateList"));
    QVERIFY(list && stack && onboarding && errorBar && errorBanner && retryButton && statusLabel);
    QVERIFY(detailError && detailBadge && primaryButton && previewText && templateList);

    // 1) 无效索引 JSON：不崩溃、保留原来源（无）、显示内联错误与重试
    const QString badIndex = env.temp.filePath(QStringLiteral("bad-index.json"));
    QVERIFY(writeFileData(badIndex, QByteArrayLiteral("{ broken json")));
    QString error;
    QVERIFY(!dialog.importIndexFile(badIndex, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("导入市场索引失败")));
    QVERIFY(retryButton->isVisible());
    QVERIFY(env.market.sourceKind() == MarketSourceKind::None);
    QCOMPARE(stack->currentIndex(), 1);
    QVERIFY(onboarding->isVisible());
    QVERIFY(statusLabel->text().contains(QStringLiteral("导入市场索引失败")));
    clickButton(retryButton);
    QCoreApplication::processEvents();
    QVERIFY(errorBar->isVisible());
    QVERIFY(statusLabel->text().contains(QStringLiteral("导入市场索引失败")));
    QVERIFY(env.market.sourceKind() == MarketSourceKind::None);

    // 2) 缺失包：条目保留、详情错误、主按钮禁用、不崩溃
    const QString missingDir = env.temp.filePath(QStringLiteral("missing-market"));
    const QString missingIndex = missingDir + QStringLiteral("/index.json");
    QJsonArray missingItems;
    missingItems.append(makeMarketItemObject(
        QStringLiteral("com.example.missing"), QStringLiteral("缺失包模板"),
        QStringLiteral("1.0.0"), QStringLiteral("Some Author"), QStringLiteral("MIT"),
        QStringLiteral("测试"), {QStringLiteral("缺失")}, QStringLiteral("包文件缺失的条目。"),
        QStringLiteral("packages/missing.qingmo-template"), QByteArray(), false,
        QStringLiteral("# 索引预览")));
    QVERIFY(writeMarketIndexFile(missingIndex, QStringLiteral("缺失包集市"), missingItems));
    QVERIFY2(dialog.importIndexFile(missingIndex, &error), qPrintable(error));
    QVERIFY(!errorBar->isVisible());
    QCOMPARE(env.market.items().size(), 1);
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->data(ExtensionCardRole::Badge).toString(),
             QStringLiteral("文件缺失"));
    QVERIFY(dialog.selectItem(QStringLiteral("com.example.missing")));
    QCoreApplication::processEvents();
    QCOMPARE(detailBadge->text(), QStringLiteral("文件缺失"));
    QVERIFY(detailError->isVisible());
    QVERIFY(detailError->text().contains(QStringLiteral("包文件缺失")));
    QVERIFY(!primaryButton->isEnabled());
    QVERIFY(primaryButton->toolTip().contains(QStringLiteral("包文件缺失")));
    QVERIFY(!templateList->isVisible());
    QVERIFY(previewText->toPlainText().contains(QStringLiteral("# 索引预览")));
    clickButton(primaryButton);
    QCOMPARE(env.store.all().size(), 0);

    // 3) GPL 许可索引被整份拒绝，保留原来源
    const QString gplIndex = missingDir + QStringLiteral("/gpl-index.json");
    QJsonArray gplItems;
    gplItems.append(makeMarketItemObject(
        QStringLiteral("com.example.gpl"), QStringLiteral("GPL 模板包"),
        QStringLiteral("1.0.0"), QStringLiteral("Author"), QStringLiteral("GPL-3.0"),
        QStringLiteral("测试"), {}, QStringLiteral("非法许可。"),
        QStringLiteral("packages/missing.qingmo-template"), QByteArray(), false));
    QVERIFY(writeMarketIndexFile(gplIndex, QStringLiteral("非法许可集市"), gplItems));
    QVERIFY(!dialog.importIndexFile(gplIndex, &error));
    QVERIFY(error.contains(QStringLiteral("GPL")) || error.contains(QStringLiteral("许可")));
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("导入市场索引失败")));
    QVERIFY(env.market.sourceKind() == MarketSourceKind::IndexFile);
    QCOMPARE(env.market.sourceName(), QStringLiteral("缺失包集市"));
    QCOMPARE(list->count(), 1);

    // 4) 不存在的目录：错误态且不丢原来源
    QVERIFY(!dialog.loadLocalDirectory(env.temp.filePath(QStringLiteral("not-here")), &error));
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("加载本地文件夹失败")));
    QVERIFY(env.market.sourceKind() == MarketSourceKind::IndexFile);
    QCOMPARE(env.market.sourceName(), QStringLiteral("缺失包集市"));
}

void TestExtensionUi::themePaletteAndContrast()
{
    const QList<ThemeInfo> themes = availableThemes();
    QVERIFY(themes.size() >= 2);
    for (const ThemeInfo& info : themes) {
        const Theme theme = makeThemeById(info.id);
        const ExtensionUiColors c = extensionUiColors(theme);
        auto checkContrast = [&](const QColor& fg, const QColor& bg, qreal minRatio,
                                 const QString& label) {
            const qreal ratio = contrastRatio(fg, bg);
            QVERIFY2(ratio >= minRatio,
                     qPrintable(QStringLiteral("主题 %1 的 %2 对比度不足：%3 < %4")
                                    .arg(info.id, label)
                                    .arg(ratio, 0, 'f', 2)
                                    .arg(minRatio, 0, 'f', 2)));
        };
        checkContrast(c.text, c.panelBg, 4.4, QStringLiteral("正文/面板"));
        checkContrast(c.textOnWindow, c.windowBg, 4.4, QStringLiteral("正文/窗口"));
        checkContrast(c.mutedOnPanel, c.panelBg, 4.4, QStringLiteral("次要文字/面板"));
        checkContrast(c.mutedOnWindow, c.windowBg, 4.4, QStringLiteral("次要文字/窗口"));
        checkContrast(c.editorText, c.editorBg, 4.4, QStringLiteral("输入文字/输入框"));
        checkContrast(c.accentOnPanel, c.panelBg, 4.4, QStringLiteral("强调文字/面板"));
        checkContrast(c.accentOnSoft, c.accentSoftBg, 4.4, QStringLiteral("强调文字/浅底"));
        checkContrast(c.accentOnWindow, c.windowBg, 4.4, QStringLiteral("强调文字/窗口"));
        checkContrast(c.accentText, c.accent, 4.4, QStringLiteral("主按钮文字/强调底色"));
        checkContrast(c.focusOnAccent, c.accent, 3.0, QStringLiteral("主按钮焦点/强调底色"));
        checkContrast(c.errorFg, c.errorBg, 4.4, QStringLiteral("错误文字/错误浅底"));
        checkContrast(c.successFg, c.successBg, 4.4, QStringLiteral("成功文字/成功浅底"));
        checkContrast(c.warningFg, c.warningBg, 4.4, QStringLiteral("警告文字/警告浅底"));
        checkContrast(c.errorOnWindow, c.windowBg, 4.4, QStringLiteral("错误文字/窗口"));
        checkContrast(c.successOnWindow, c.windowBg, 4.4, QStringLiteral("成功文字/窗口"));
        checkContrast(c.warningOnWindow, c.windowBg, 4.4, QStringLiteral("警告文字/窗口"));

        const QString qss = extensionUiStyleSheet(c);
        QVERIFY(!qss.isEmpty());
        QVERIFY2(!qss.contains(QLatin1Char('@')), qPrintable(info.id));
        QVERIFY(qss.contains(QStringLiteral("QDialog[extDialog=\"true\"]")));
        QVERIFY(qss.contains(QStringLiteral("QListWidget#PluginList")));
        QVERIFY(qss.contains(QStringLiteral("QListWidget#MarketPackageList")));
    }

    PluginUiEnv pluginEnv;
    PluginManagerDialog pluginDialog(&pluginEnv.manager);
    pluginDialog.setTheme(makeThemeById(defaultDarkThemeId()));
    QVERIFY(pluginDialog.currentTheme().dark);
    const QColor expectedDarkPlaceholder =
        extensionUiColors(makeThemeById(defaultDarkThemeId())).mutedOnWindow;
    auto* pluginSearch = childOf<QLineEdit>(&pluginDialog, QStringLiteral("PluginSearch"));
    QVERIFY(pluginSearch != nullptr);
    QCOMPARE(pluginSearch->palette().color(QPalette::PlaceholderText), expectedDarkPlaceholder);
    pluginDialog.setTheme(makeThemeById(defaultLightThemeId()));
    QVERIFY(!pluginDialog.currentTheme().dark);
    MarketUiEnv marketEnv;
    TemplateMarketDialog marketDialog(&marketEnv.market);
    marketDialog.setTheme(makeThemeById(defaultDarkThemeId()));
    QVERIFY(marketDialog.currentTheme().dark);
    QVERIFY(childOf<QLineEdit>(&marketDialog, QStringLiteral("MarketSearch")) != nullptr);
    QCOMPARE(childOf<QLineEdit>(&marketDialog, QStringLiteral("MarketSearch"))
                 ->palette().color(QPalette::PlaceholderText),
             expectedDarkPlaceholder);
    marketDialog.setTheme(makeThemeById(defaultLightThemeId()));
    QVERIFY(!marketDialog.currentTheme().dark);
}

void TestExtensionUi::visualScreenshots()
{
    if (!screenshotsEnabled()) {
        return;
    }
    const QString shots = screenshotsDir();
    QVERIFY(QDir().mkpath(shots));

    // 插件管理：空态亮/暗、最小尺寸、正常与不兼容、安装确认
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        applyTheme(&dialog, false);
        saveShot(&dialog, QStringLiteral("plugin_empty_light"));
        applyTheme(&dialog, true);
        saveShot(&dialog, QStringLiteral("plugin_empty_dark"));
        dialog.resize(640, 400);
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("plugin_empty_min_dark"));
    }
    {
        PluginUiEnv env;
        QVERIFY(env.temp.isValid());
        QVERIFY(copyDirRecursive(examplePluginDir(), env.builtinDir + QStringLiteral("/student-kit")));
        QVERIFY(writePluginVariant(
            env.userDir + QStringLiteral("/old-kit"),
            QJsonObject{{QStringLiteral("id"), QStringLiteral("com.example.old-kit")},
                        {QStringLiteral("name"), QStringLiteral("旧版工具箱")},
                        {QStringLiteral("apiVersion"), 2}}));
        QVERIFY(writeFileData(env.userDir + QStringLiteral("/broken/plugin.json"),
                              QByteArrayLiteral("{ bad manifest")));
        env.manager.scan();
        PluginManagerDialog dialog(&env.manager);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        applyTheme(&dialog, false);
        QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.student-kit")));
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("plugin_detail_light"));
        if (auto* scroll = childOf<QScrollArea>(&dialog, QStringLiteral("PluginDetailScroll"))) {
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            QCoreApplication::processEvents();
            saveShot(&dialog, QStringLiteral("plugin_detail_bottom_light"));
            scroll->verticalScrollBar()->setValue(0);
            QCoreApplication::processEvents();
        }
        applyTheme(&dialog, true);
        saveShot(&dialog, QStringLiteral("plugin_detail_dark"));
        dialog.resize(640, 400);
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("plugin_detail_min_dark"));
        dialog.resize(720, 480);
        QCoreApplication::processEvents();
        QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.old-kit")));
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("plugin_incompatible_dark"));
        applyTheme(&dialog, false);
        QVERIFY(dialog.selectPlugin(QStringLiteral("broken")));
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("plugin_invalid_light"));

        // 安装确认框（带冲突策略）
        SnippetTemplate existing;
        existing.category = QStringLiteral("学习");
        existing.name = QStringLiteral("复习提纲");
        existing.content = QStringLiteral("本地已有内容");
        QString addError;
        env.store.add(&existing, &addError);
        env.store.save();
        const PluginPackagePreview preview = env.manager.inspectPackage(examplePluginBundle());
        PluginInstallConfirmDialog confirm(preview);
        confirm.show();
        QTRY_VERIFY(confirm.isVisible());
        confirm.setTheme(makeThemeById(defaultLightThemeId()));
        QCoreApplication::processEvents();
        saveShot(&confirm, QStringLiteral("plugin_install_confirm_light"));
        if (auto* policyCombo = childOf<QComboBox>(&confirm, QStringLiteral("PluginInstallPolicyCombo"))) {
            selectComboData(policyCombo, static_cast<int>(TemplateImportConflictPolicy::Overwrite));
            QTest::qWait(30);
            QCoreApplication::processEvents();
            saveShot(&confirm, QStringLiteral("plugin_install_overwrite_light"));
            selectComboData(policyCombo, static_cast<int>(TemplateImportConflictPolicy::Rename));
            QCoreApplication::processEvents();
        }
        confirm.setTheme(makeThemeById(defaultDarkThemeId()));
        QCoreApplication::processEvents();
        saveShot(&confirm, QStringLiteral("plugin_install_confirm_dark"));
    }

    // 模板集市：引导/暗色/详情/覆盖警示/错误/最小尺寸
    {
        MarketUiEnv env;
        QVERIFY(env.temp.isValid());
        TemplateMarketDialog dialog(&env.market);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        applyTheme(&dialog, false);
        saveShot(&dialog, QStringLiteral("market_onboarding_light"));
        applyTheme(&dialog, true);
        saveShot(&dialog, QStringLiteral("market_onboarding_dark"));
    }
    {
        MarketUiEnv env;
        QVERIFY(env.temp.isValid());
        SnippetTemplate local;
        local.category = QStringLiteral("学术");
        local.name = QStringLiteral("开题报告提纲");
        local.content = QStringLiteral("本地保护内容");
        QString error;
        env.store.add(&local, &error);
        env.store.save();
        const QString indexPath = prepareSingleAcademicMarket(env.root);
        TemplateMarketDialog dialog(&env.market);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        applyTheme(&dialog, false);
        QVERIFY2(dialog.importIndexFile(indexPath, &error), qPrintable(error));
        QVERIFY(dialog.selectItem(QStringLiteral("com.example.academic")));
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("market_detail_light"));
        auto* detailScroll = childOf<QScrollArea>(&dialog, QStringLiteral("MarketDetailScroll"));
        if (detailScroll) {
            detailScroll->verticalScrollBar()->setValue(detailScroll->verticalScrollBar()->maximum());
            QCoreApplication::processEvents();
            saveShot(&dialog, QStringLiteral("market_conflict_light"));
            dialog.setConflictPolicy(TemplateImportConflictPolicy::Overwrite);
            QCoreApplication::processEvents();
            saveShot(&dialog, QStringLiteral("market_conflict_overwrite_light"));
            applyTheme(&dialog, true);
            dialog.setConflictPolicy(TemplateImportConflictPolicy::Rename);
            QCoreApplication::processEvents();
            saveShot(&dialog, QStringLiteral("market_conflict_dark"));
            detailScroll->verticalScrollBar()->setValue(0);
            QCoreApplication::processEvents();
        }
        saveShot(&dialog, QStringLiteral("market_detail_dark"));
        dialog.resize(720, 480);
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("market_detail_min_dark"));
    }
    {
        MarketUiEnv env;
        QVERIFY(env.temp.isValid());
        const QString missingDir = env.temp.filePath(QStringLiteral("missing-market"));
        const QString missingIndex = missingDir + QStringLiteral("/index.json");
        QJsonArray items;
        items.append(makeMarketItemObject(
            QStringLiteral("com.example.missing"), QStringLiteral("缺失包模板"),
            QStringLiteral("1.0.0"), QStringLiteral("Some Author"), QStringLiteral("MIT"),
            QStringLiteral("测试"), {QStringLiteral("缺失")}, QStringLiteral("包文件缺失的条目。"),
            QStringLiteral("packages/missing.qingmo-template"), QByteArray(), false,
            QStringLiteral("# 索引预览")));
        QVERIFY(writeMarketIndexFile(missingIndex, QStringLiteral("缺失包集市"), items));
        TemplateMarketDialog dialog(&env.market);
        dialog.show();
        QTRY_VERIFY(dialog.isVisible());
        applyTheme(&dialog, true);
        QString error;
        QVERIFY2(dialog.importIndexFile(missingIndex, &error), qPrintable(error));
        QVERIFY(dialog.selectItem(QStringLiteral("com.example.missing")));
        QCoreApplication::processEvents();
        saveShot(&dialog, QStringLiteral("market_missing_dark"));
    }
}

void TestExtensionUi::pluginDialogPhase2Contributions()
{
    PluginUiEnv env;
    QVERIFY(env.temp.isValid());
    const QString demoDir = exampleThemeDemoDir();
    QVERIFY2(QFileInfo::exists(demoDir + QStringLiteral("/plugin.json")), qPrintable(demoDir));
    QVERIFY(QDir().mkpath(env.builtinDir + QStringLiteral("/theme-demo")));
    QVERIFY(copyDirRecursive(demoDir, env.builtinDir + QStringLiteral("/theme-demo")));
    env.manager.scan();

    PluginManagerDialog dialog(&env.manager);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();
    QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.theme-demo")));
    QCoreApplication::processEvents();

    auto* permissionsRow = childOf<QWidget>(&dialog, QStringLiteral("PluginPermissionsRow"));
    auto* contributions = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailContributions"));
    auto* badge = childOf<QLabel>(&dialog, QStringLiteral("PluginDetailBadge"));
    QVERIFY(permissionsRow && contributions && badge);
    QCOMPARE(badge->text(), QStringLiteral("已启用"));

    QStringList chipTexts;
    for (QLabel* label : permissionsRow->findChildren<QLabel*>()) {
        if (!label->text().isEmpty()) {
            chipTexts.append(label->text());
        }
    }
    const QString chips = chipTexts.join(QStringLiteral(" | "));
    QVERIFY2(chips.contains(QStringLiteral("导出样式")), qPrintable(chips));
    QVERIFY2(chips.contains(QStringLiteral("主题")), qPrintable(chips));
    QVERIFY2(contributions->text().contains(QStringLiteral("2 个主题")),
             qPrintable(contributions->text()));
    QVERIFY2(contributions->text().contains(QStringLiteral("导出样式 1 项")),
             qPrintable(contributions->text()));
    QVERIFY(contributions->text().contains(QStringLiteral("个模板")));
    QVERIFY(contributions->text().contains(QStringLiteral("个命令")));
    QVERIFY(env.manager.exportStylesCss().contains(QStringLiteral("line-height: 170%")));
    const QVector<Theme> pluginThemes = env.manager.pluginThemes();
    QCOMPARE(pluginThemes.size(), 2);
    QVERIFY(!pluginThemes.at(0).previewCss(10).isEmpty());
    QVERIFY(!pluginThemes.at(0).appStyleSheet().isEmpty());
    QVERIFY(pluginThemes.at(0).previewCss(10).contains(pluginThemes.at(0).previewText.name(),
                                                       Qt::CaseInsensitive));
    QVERIFY(pluginThemes.at(0).previewCss(10).contains(pluginThemes.at(0).previewCodeBg.name(),
                                                       Qt::CaseInsensitive));

    applyTheme(&dialog, true);
    saveShot(&dialog, QStringLiteral("plugin_theme_demo_dark"));
    applyTheme(&dialog, false);
    saveShot(&dialog, QStringLiteral("plugin_theme_demo_light"));

    // 插件主题可直接应用到扩展对话框并保持亮色对比度
    dialog.setTheme(pluginThemes.at(0));
    QCoreApplication::processEvents();
    saveShot(&dialog, QStringLiteral("plugin_theme_demo_plugin_theme"));
    dialog.setTheme(makeThemeById(defaultLightThemeId()));
    QCoreApplication::processEvents();

    // 禁用后贡献撤下，但详情仍展示 manifest 声明的权限与贡献
    QVERIFY(dialog.setPluginEnabled(QStringLiteral("com.example.theme-demo"), false));
    QCoreApplication::processEvents();
    QVERIFY(dialog.selectPlugin(QStringLiteral("com.example.theme-demo")));
    QCoreApplication::processEvents();
    QVERIFY(env.manager.exportStylesCss().isEmpty());
    QVERIFY(env.manager.pluginThemes().isEmpty());
    QVERIFY(contributions->text().contains(QStringLiteral("2 个主题")));
    saveShot(&dialog, QStringLiteral("plugin_theme_demo_disabled_light"));

    QVERIFY(dialog.setPluginEnabled(QStringLiteral("com.example.theme-demo"), true));
    QCOMPARE(env.manager.pluginThemes().size(), 2);
    QVERIFY(env.manager.exportStylesCss().contains(QStringLiteral("line-height: 170%")));
}

void TestExtensionUi::marketDialogRemotePhase2()
{
    MarketUiEnv env;
    QVERIFY(env.temp.isValid());
    const QString cacheDir = env.root + QStringLiteral("/remote-cache");
    env.market.setCacheDirectory(cacheDir);
    env.market.setAllowInsecureLocalhostForTesting(true);
    env.market.setRemoteTimeoutMs(5000);

    UiMockHttpServer server;
    QVERIFY(server.start());
    const QByteArray pkgBytes = readFileData(exampleAcademicPackage());
    QVERIFY(!pkgBytes.isEmpty());
    const QString indexUrl = server.url(QStringLiteral("/market/index.json"));
    const QString pkgPath = QStringLiteral("/market/packages/academic.qingmo-template");
    const QJsonObject item = makeMarketItemObject(
        QStringLiteral("com.example.academic"), QStringLiteral("远程学术模板包"),
        QStringLiteral("1.2.0"), QStringLiteral("Example Author"), QStringLiteral("MIT"),
        QStringLiteral("学术"), {QStringLiteral("论文")}, QStringLiteral("在线集市条目。"),
        QStringLiteral("packages/academic.qingmo-template"), pkgBytes, true,
        QStringLiteral("# 远程预览\n学术模板"));
    QByteArray indexBody;
    {
        QJsonObject root;
        root.insert(QStringLiteral("format"), QStringLiteral("qingmo-market"));
        root.insert(QStringLiteral("version"), 1);
        root.insert(QStringLiteral("name"), QStringLiteral("在线测试集市"));
        root.insert(QStringLiteral("updatedAt"), QStringLiteral("2026-12-17T00:00:00Z"));
        root.insert(QStringLiteral("items"), QJsonArray{item});
        indexBody = QJsonDocument(root).toJson(QJsonDocument::Compact);
    }
    int mode = 0;
    server.handler = [&](const QByteArray& target) -> UiMockHttpResponse {
        UiMockHttpResponse response;
        if (target == pkgPath.toUtf8()) {
            response.body = pkgBytes;
            return response;
        }
        if (target == "/market/index.json") {
            if (mode == 1) {
                response.status = 500;
                response.body = "server error";
                return response;
            }
            response.body = indexBody;
            return response;
        }
        response.status = 404;
        response.body = "missing";
        return response;
    };

    TemplateMarketDialog dialog(&env.market);
    auto* list = childOf<QListWidget>(&dialog, QStringLiteral("MarketPackageList"));
    auto* sourceLabel = childOf<ElidedLabel>(&dialog, QStringLiteral("MarketSourceLabel"));
    auto* remoteInfo = childOf<QLabel>(&dialog, QStringLiteral("MarketRemoteInfo"));
    auto* errorBar = childOf<QWidget>(&dialog, QStringLiteral("MarketErrorBar"));
    auto* errorBanner = childOf<QLabel>(&dialog, QStringLiteral("MarketErrorBanner"));
    auto* retryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketRetryButton"));
    auto* statusLabel = childOf<QLabel>(&dialog, QStringLiteral("MarketStatusLabel"));
    auto* primaryButton = childOf<QPushButton>(&dialog, QStringLiteral("MarketPrimaryButton"));
    auto* previewText = childOf<QPlainTextEdit>(&dialog, QStringLiteral("MarketPreviewText"));
    auto* conflictSummary = childOf<QLabel>(&dialog, QStringLiteral("MarketConflictSummary"));
    auto* badgesRow = childOf<QWidget>(&dialog, QStringLiteral("MarketDetailBadgesRow"));
    auto* sourceButton = childOf<QToolButton>(&dialog, QStringLiteral("MarketSourceButton"));
    QVERIFY(list && sourceLabel && remoteInfo && errorBar && errorBanner && retryButton);
    QVERIFY(statusLabel && primaryButton && previewText && conflictSummary && badgesRow);
    QVERIFY(sourceButton);
    QMenu* menu = sourceButton->menu();
    QVERIFY(menu);
    QAction* enterAction = nullptr;
    QAction* clearAction = nullptr;
    for (QAction* action : menu->actions()) {
        if (action->objectName() == QStringLiteral("MarketActionEnterRemoteUrl")) {
            enterAction = action;
        } else if (action->objectName() == QStringLiteral("MarketActionClearCache")) {
            clearAction = action;
        }
    }
    QVERIFY(enterAction && clearAction);
    QVERIFY(enterAction->text().contains(QStringLiteral("在线集市地址")));
    QVERIFY(enterAction->toolTip().contains(QStringLiteral("HTTPS")));
    QVERIFY(clearAction->text().contains(QStringLiteral("清除网络缓存")));

    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    QCoreApplication::processEvents();
    // 打开对话框不会自动联网
    QVERIFY(server.requestLines.isEmpty());
    QVERIFY(!remoteInfo->isVisible());

    // 来源菜单输入地址：取消不请求、不改变来源
    dialog.setRemoteUrlPromptHandler([](QString* url) {
        *url = QString();
        return false;
    });
    enterAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(server.requestLines.isEmpty());
    QVERIFY(!errorBar->isVisible());
    QCOMPARE(env.market.sourceKind(), MarketSourceKind::None);

    // 非 HTTPS 非本机地址：横幅报错且不发起请求
    dialog.setRemoteUrlPromptHandler([](QString* url) {
        *url = QStringLiteral("http://example.com/index.json");
        return true;
    });
    enterAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("加载在线集市失败")));
    QVERIFY2(errorBanner->text().contains(QStringLiteral("HTTPS")),
             qPrintable(errorBanner->text()));
    QCOMPARE(env.market.sourceKind(), MarketSourceKind::None);
    QVERIFY(server.requestLines.isEmpty());

    // 合法 HTTPS/测试地址：来源菜单触发加载并刷新界面
    dialog.setRemoteUrlPromptHandler([&indexUrl](QString* url) {
        *url = indexUrl;
        return true;
    });
    enterAction->trigger();
    QCoreApplication::processEvents();
    QString error;
    QVERIFY(!errorBar->isVisible());
    QCOMPARE(env.market.sourceKind(), MarketSourceKind::RemoteIndex);
    QCOMPARE(list->count(), 1);
    QVERIFY(sourceLabel->fullText().contains(QStringLiteral("在线来源")));
    QVERIFY(sourceLabel->fullText().contains(indexUrl));
    QVERIFY(remoteInfo->isVisible());
    QVERIFY2(remoteInfo->text().contains(QStringLiteral("在线来源已加载")),
             qPrintable(remoteInfo->text()));
    QVERIFY(remoteInfo->text().contains(QStringLiteral("仅手动刷新")));
    QVERIFY(remoteInfo->text().contains(QStringLiteral("不发送遥测")));
    QVERIFY(!remoteInfo->accessibleName().isEmpty());
    QVERIFY(primaryButton->isEnabled());
    QVERIFY2(conflictSummary->text().contains(QStringLiteral("远程条目")),
             qPrintable(conflictSummary->text()));
    QVERIFY2(previewText->toPlainText().contains(QStringLiteral("远程预览")),
             qPrintable(previewText->toPlainText()));
    QString badges;
    for (QLabel* label : badgesRow->findChildren<QLabel*>()) {
        badges += label->text() + QStringLiteral("|");
    }
    QVERIFY2(badges.contains(QStringLiteral("在线条目")), qPrintable(badges));
    QCOMPARE(server.requestLines.size(), 1);
    saveShot(&dialog, QStringLiteral("market_remote_online_light"));
    applyTheme(&dialog, true);
    saveShot(&dialog, QStringLiteral("market_remote_online_dark"));
    applyTheme(&dialog, false);

    // 安装远程条目：下载并写入离线缓存
    const MarketOperationResult installed =
        dialog.installItemById(QStringLiteral("com.example.academic"));
    QVERIFY2(installed.ok, qPrintable(installed.error));
    QVERIFY(storeHasTemplate(&env.store, QStringLiteral("学术"), QStringLiteral("开题报告提纲")));
    QVERIFY(QFileInfo::exists(cacheDir + QStringLiteral("/packages/") + sha256HexOf(pkgBytes)
                              + QStringLiteral(".qingmo-template")));
    QCOMPARE(primaryButton->text(), QStringLiteral("已安装"));
    saveShot(&dialog, QStringLiteral("market_remote_installed_light"));

    // 网络失败回退离线缓存：错误横幅可重试 + 离线横幅 + 条目保留
    mode = 1;
    error.clear();
    QVERIFY(!dialog.loadRemoteIndex(QUrl(indexUrl), &error));
    QVERIFY2(error.contains(QStringLiteral("HTTP 500")), qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("离线缓存")), qPrintable(error));
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("HTTP 500")));
    QVERIFY(retryButton->isVisible());
    QVERIFY(remoteInfo->isVisible());
    QVERIFY2(remoteInfo->text().contains(QStringLiteral("离线缓存")),
             qPrintable(remoteInfo->text()));
    QVERIFY(env.market.isRemoteOfflineCache());
    QCOMPARE(list->count(), 1);
    QVERIFY(sourceLabel->fullText().contains(indexUrl));
    QVERIFY(statusLabel->text().contains(QStringLiteral("加载在线集市失败")));
    saveShot(&dialog, QStringLiteral("market_remote_offline_light"));

    mode = 0;
    clickButton(retryButton);
    QCoreApplication::processEvents();
    QVERIFY(!errorBar->isVisible());
    QVERIFY(!env.market.isRemoteOfflineCache());
    QVERIFY(remoteInfo->text().contains(QStringLiteral("在线来源已加载")));
    QCOMPARE(list->count(), 1);

    // 404 且目标 URL 无缓存：保留原来源与条目并显示错误
    error.clear();
    QVERIFY(!dialog.loadRemoteIndex(QUrl(server.url(QStringLiteral("/other/index.json"))),
                                    &error));
    QVERIFY2(error.contains(QStringLiteral("HTTP 404")), qPrintable(error));
    QVERIFY(errorBar->isVisible());
    QVERIFY(errorBanner->text().contains(QStringLiteral("404")));
    QCOMPARE(env.market.sourceKind(), MarketSourceKind::RemoteIndex);
    QCOMPARE(env.market.sourcePath(), indexUrl);
    QCOMPARE(list->count(), 1);
    saveShot(&dialog, QStringLiteral("market_remote_error_404_light"));

    // 离线缓存加载不发起网络请求
    const int requestsBefore = server.requestLines.size();
    error.clear();
    QVERIFY2(dialog.loadCachedRemoteIndex(QUrl(indexUrl), &error), qPrintable(error));
    QCOMPARE(server.requestLines.size(), requestsBefore);
    QVERIFY(env.market.isRemoteOfflineCache());
    QVERIFY(remoteInfo->text().contains(QStringLiteral("离线缓存")));
    QVERIFY(!errorBar->isVisible());

    // 清除网络缓存
    error.clear();
    QVERIFY2(dialog.clearRemoteCache(&error), qPrintable(error));
    QVERIFY(!QFileInfo::exists(cacheDir + QStringLiteral("/index.json")));
    QVERIFY(statusLabel->text().contains(QStringLiteral("清除网络缓存")));

    server.stop();
}

} // namespace

int main(int argc, char** argv)
{
    // 离屏渲染 + 独立配置目录，避免污染真实用户目录
    qputenv("QT_QPA_PLATFORM", "offscreen");
    const QString configHome = QDir::temp().absoluteFilePath(
        QStringLiteral("qingmo-extui-config-%1").arg(QCoreApplication::applicationPid()));
    QDir(configHome).removeRecursively();
    QDir().mkpath(configHome);
    qputenv("XDG_CONFIG_HOME", configHome.toUtf8());

    QApplication app(argc, argv);
    TestExtensionUi tc;
    const int code = QTest::qExec(&tc, argc, argv);
    QDir(configHome).removeRecursively();
    return code;
}

#include "test_extensionui.moc"
