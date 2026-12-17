// QingMo - 自定义外观高级设置与对话框单元测试（offscreen）
#include "core/appearancesettings.h"
#include "core/markdownrenderer.h"
#include "theme.h"
#include "themehtml.h"
#include "ui/appearancesettingsdialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QPalette>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextDocument>
#include <QtTest>

#include <cmath>
#include <limits>

using namespace qingmo;

namespace {

/** 写入原始字节文件（测试辅助）。 */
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

/** 读取文件全部字节（测试辅助）。 */
QByteArray readRawFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

/** 按对象名查找指定类型子控件（测试辅助）。 */
template <typename T>
T* childOf(QObject* root, const QString& name)
{
    return root ? root->findChild<T*>(name) : nullptr;
}

/** 选择一个本机已安装的测试字体族。 */
QString pickTestFontFamily()
{
    // 以 QFontComboBox 为准（对话框使用同一数据源）；macOS 上 QFontDatabase 列出的名称
    // 可能不在下拉框可用字体中，直接选 combo 中存在的字体避免 findText 返回 -1。
    QFontComboBox probe;
    const QStringList preferred = {
        QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("DejaVu Sans"),
        QStringLiteral("Noto Sans"),
        QStringLiteral("Liberation Sans"),
    };
    for (const QString& candidate : preferred) {
        const int index = probe.findText(candidate, Qt::MatchFixedString);
        if (index >= 0) {
            return probe.itemText(index);
        }
    }
    if (probe.count() > 0) {
        for (int i = 0; i < probe.count(); ++i) {
            const QString text = probe.itemText(i).trimmed();
            if (!text.isEmpty()) {
                return text;
            }
        }
    }
    const QStringList families = QFontDatabase().families();
    return families.isEmpty() ? QStringLiteral("Sans Serif") : families.first();
}

/** 构造明显超过 64 KiB 的原始 CSS 字符串。 */
QString oversizedCss()
{
    return QStringLiteral("p { color: #123456; }\n").repeated(4000);
}

/** 保存离屏截图（仅在设置 QINGMO_APPEAR_SHOT_DIR 时写入，返回是否成功）。 */
bool saveShot(QWidget& widget, const QString& fileName)
{
    const QString dirPath = QString::fromLocal8Bit(qgetenv("QINGMO_APPEAR_SHOT_DIR"));
    if (dirPath.isEmpty()) {
        return true;
    }
    if (!QDir().mkpath(dirPath)) {
        return false;
    }
    const QPixmap pixmap = widget.grab();
    return !pixmap.isNull() && pixmap.save(QDir(dirPath).filePath(fileName));
}

/** 计算主按钮文字在主题强调色上的最佳对比度。 */
qreal bestAccentTextContrast(const Theme& theme)
{
    const QColor white(Qt::white);
    const QColor dark(QStringLiteral("#1F2328"));
    return qMax(contrastRatio(white, theme.accent), contrastRatio(dark, theme.accent));
}

} // namespace

class TestAppearance : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void defaultsNormalizationAndValidation();
    void cssSanitizerRemovesDangerousContent();
    void jsonSerializationAndFallback();
    void fileAndSettingsPersistence();
    void appearanceCssAndPageMargin();
    void dialogInitialValues();
    void dialogLivePreviewDebounce();
    void dialogResetApplyCancelKeyboard();
    void dialogValidationBlocksOversizeCss();
    void dialogThemeSwitchingAndScreenshots();
};

void TestAppearance::initTestCase()
{
    // 将 QSettings 重定向到测试目录，避免污染真实用户配置
    QStandardPaths::setTestModeEnabled(true);
    qRegisterMetaType<AppearanceSettings>("AppearanceSettings");
}

void TestAppearance::defaultsNormalizationAndValidation()
{
    AppearanceSettings def;
    QVERIFY(def.isDefault());
    QVERIFY(def.fontFamily.isEmpty());
    QCOMPARE(def.lineHeight, 0.0);
    QCOMPARE(def.pageMarginPx, -1);
    QVERIFY(def.customCss.isEmpty());

    QString error = QStringLiteral("旧错误");
    QVERIFY(def.validate(&error));
    QVERIFY(error.isEmpty());
    QCOMPARE(def.normalized(), def);
    QCOMPARE(def, AppearanceSettings());

    // 字体族：空白折叠、非法字符/超长回退空串、纯空白视为跟随主题
    AppearanceSettings s;
    s.fontFamily = QStringLiteral("  思源黑体   CN  ");
    QVERIFY(s.validate(&error));
    QCOMPARE(s.normalized().fontFamily, QStringLiteral("思源黑体 CN"));
    s.fontFamily = QStringLiteral("Bad;Font");
    QVERIFY(!s.validate(&error));
    QVERIFY(error.contains(QStringLiteral("字体族")));
    QVERIFY(s.normalized().fontFamily.isEmpty());
    error.clear();
    s.fontFamily = QStringLiteral("Bad{");
    QVERIFY(!s.validate(&error));
    QVERIFY(!error.isEmpty());
    s.fontFamily = QStringLiteral("Bad\"Quote");
    QVERIFY(!s.validate(&error));
    s.fontFamily = QStringLiteral("Font\nName");
    QVERIFY(!s.validate(&error));
    QVERIFY(s.normalized().fontFamily.isEmpty());
    s.fontFamily = QString(129, QLatin1Char('a'));
    QVERIFY(!s.validate(&error));
    QVERIFY(error.contains(QStringLiteral("128")));
    QVERIFY(s.normalized().fontFamily.isEmpty());
    s.fontFamily = QString(128, QLatin1Char('a'));
    QVERIFY(s.validate(&error));
    QCOMPARE(s.normalized().fontFamily.size(), 128);
    s.fontFamily = QStringLiteral("   ");
    QVERIFY(s.validate(&error));
    QVERIFY(s.normalized().fontFamily.isEmpty());
    QVERIFY(s.normalized().isDefault());

    // 行距：0 或 [1.0, 2.5]，两位小数舍入，非法回退 0
    const double validLineHeights[] = {0.0, 1.0, 1.6, 2.5};
    for (double v : validLineHeights) {
        s = AppearanceSettings();
        s.lineHeight = v;
        QVERIFY(s.validate(&error));
        QCOMPARE(s.normalized().lineHeight, v);
    }
    s = AppearanceSettings();
    s.lineHeight = 1.234;
    QVERIFY(s.validate(&error));
    QCOMPARE(s.normalized().lineHeight, 1.23);
    s.lineHeight = 1.555;
    QCOMPARE(s.normalized().lineHeight, 1.56);
    const double invalidLineHeights[] = {0.5, -1.0, 3.0, 99.0};
    for (double v : invalidLineHeights) {
        s = AppearanceSettings();
        s.lineHeight = v;
        QVERIFY(!s.validate(&error));
        QVERIFY(error.contains(QStringLiteral("行距")));
        QCOMPARE(s.normalized().lineHeight, 0.0);
    }
    s = AppearanceSettings();
    s.lineHeight = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!s.validate(&error));
    QCOMPARE(s.normalized().lineHeight, 0.0);
    s.lineHeight = std::numeric_limits<double>::infinity();
    QVERIFY(!s.validate(&error));
    QCOMPARE(s.normalized().lineHeight, 0.0);

    // 页边距：-1 或 [0, 120]，越界回退 -1
    const int validMargins[] = {-1, 0, 30, 120};
    for (int v : validMargins) {
        s = AppearanceSettings();
        s.pageMarginPx = v;
        QVERIFY(s.validate(&error));
        QCOMPARE(s.normalized().pageMarginPx, v);
    }
    const int invalidMargins[] = {-2, -100, 121, 999};
    for (int v : invalidMargins) {
        s = AppearanceSettings();
        s.pageMarginPx = v;
        QVERIFY(!s.validate(&error));
        QVERIFY(error.contains(QStringLiteral("页边距")));
        QCOMPARE(s.normalized().pageMarginPx, -1);
    }

    // 自定义 CSS：边界字节、超限校验与规范化清洗
    s = AppearanceSettings();
    s.customCss = QStringLiteral("p { color: #123456; }");
    QVERIFY(s.validate(&error));
    QCOMPARE(s.normalized().customCss, QStringLiteral("p { color: #123456; }"));

    const QString prefix = QStringLiteral("p { color: #123; }");
    QString boundary = prefix + QString(AppearanceSettings::kCssMaxBytes - prefix.toUtf8().size(),
                                         QLatin1Char(' '));
    QCOMPARE(boundary.toUtf8().size(), AppearanceSettings::kCssMaxBytes);
    s.customCss = boundary;
    QVERIFY(s.validate(&error));
    QCOMPARE(s.normalized().customCss, prefix);
    s.customCss = boundary + QLatin1Char(' ');
    QVERIFY(!s.validate(&error));
    QVERIFY(error.contains(QStringLiteral("64 KiB")) || error.contains(QStringLiteral("上限")));

    const QString huge = oversizedCss();
    QVERIFY(huge.toUtf8().size() > AppearanceSettings::kCssMaxBytes);
    s.customCss = huge;
    QVERIFY(!s.validate(&error));
    QVERIFY(s.normalized().customCss.isEmpty());

    // 综合脏数据规范化后必须重新通过校验
    AppearanceSettings dirty;
    dirty.fontFamily = QStringLiteral("Bad;");
    dirty.lineHeight = 9.0;
    dirty.pageMarginPx = 999;
    dirty.customCss = QStringLiteral("@import url(http://evil); p { color: red; }");
    QVERIFY(!dirty.validate(&error));
    const AppearanceSettings clean = dirty.normalized();
    QVERIFY(clean.validate(&error));
    QVERIFY(clean.fontFamily.isEmpty());
    QCOMPARE(clean.lineHeight, 0.0);
    QCOMPARE(clean.pageMarginPx, -1);
    QVERIFY(!clean.customCss.contains(QStringLiteral("import")));
    QVERIFY(clean.customCss.contains(QStringLiteral("color: red")));
}

void TestAppearance::cssSanitizerRemovesDangerousContent()
{
    const QString dirty = QStringLiteral(
        "/* 注释 */\n"
        "@import url(http://evil.example/a.css);\n"
        "@media screen { p { color: red; } }\n"
        "@font-face { font-family: x; src: url(http://evil.example/f.woff); }\n"
        "body { color: #123456; background: url(https://tracker.example/p.gif); behavior: url(x.htc); }\n"
        "p { width: expression(alert(1)); font-family: \"思源黑体 CN\"; }\n"
        "a { background-image: url(data:image/png;base64,AAAA); color: #654321; }\n"
        "div { -moz-binding: url(x); cursor: url(file:///etc/passwd); }\n"
        "span { color: java\nscript:alert(1); font-size: 14px; }\n"
        "b { color: exp/**/ression(1); text-decoration: underline; }\n"
        "i { color: \\75 rl(evil); margin: 1px; }\n"
        "</style><script>alert(1)</script>\n"
        "h1 { font-size: 18px; }\n");
    const QString clean = sanitizeCustomCss(dirty);

    QVERIFY(!clean.contains(QStringLiteral("@import"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("@media"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("@font-face"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("http"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("https"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("url("), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("expression"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("javascript"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("behavior"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("-moz-binding"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("file:"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("data:"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("script"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QStringLiteral("alert"), Qt::CaseInsensitive));
    QVERIFY(!clean.contains(QLatin1Char('<')));
    QVERIFY(!clean.contains(QLatin1Char('>')));
    QVERIFY(!clean.contains(QStringLiteral("\\")));

    // 同规则内的合法声明保留
    QVERIFY(clean.contains(QStringLiteral("body { color: #123456; }")));
    QVERIFY(clean.contains(QStringLiteral("font-family: \"思源黑体 CN\";")));
    QVERIFY(clean.contains(QStringLiteral("a { color: #654321; }")));
    QVERIFY(clean.contains(QStringLiteral("font-size: 14px;")));
    QVERIFY(clean.contains(QStringLiteral("text-decoration: underline;")));
    QVERIFY(clean.contains(QStringLiteral("i { margin: 1px; }")));
    QVERIFY(clean.contains(QStringLiteral("h1 { font-size: 18px; }")));

    // 正常 CSS 与中文字体名保持原样
    const QString normal = QStringLiteral(
        "h1 { color: #123456; font-size: 18px; }\n"
        "p { font-family: \"思源黑体 CN\", \"Noto Sans CJK SC\"; }\n"
        ".panel > a:hover { text-decoration: underline; }");
    QCOMPARE(sanitizeCustomCss(normal), normal);
    // 清洗幂等
    QCOMPARE(sanitizeCustomCss(normal), sanitizeCustomCss(sanitizeCustomCss(normal)));
    QCOMPARE(sanitizeCustomCss(clean), clean);

    // 注释/空白/未闭合注释
    QVERIFY(sanitizeCustomCss(QStringLiteral("/* only comment */")).isEmpty());
    QVERIFY(sanitizeCustomCss(QStringLiteral("   \n\t ")).isEmpty());
    QVERIFY(sanitizeCustomCss(QStringLiteral("p { color: red; } /* unclosed")).contains(
        QStringLiteral("p { color: red; }")));
    QVERIFY(sanitizeCustomCss(QStringLiteral("@import \"x.css\"")).isEmpty());
    QVERIFY(sanitizeCustomCss(QStringLiteral("</style><style>")).isEmpty());
    QVERIFY(!sanitizeCustomCss(QStringLiteral("p { background: u r l (http://a); }"))
                 .contains(QStringLiteral("http")));
    const QString tagInsideBlock = sanitizeCustomCss(QStringLiteral("p { color: red; <style> }"));
    QVERIFY(!tagInsideBlock.contains(QLatin1Char('<')));
    QVERIFY(!tagInsideBlock.contains(QStringLiteral("style")));
    QVERIFY(tagInsideBlock.contains(QStringLiteral("color: red")));
}

void TestAppearance::jsonSerializationAndFallback()
{
    AppearanceSettings original;
    original.fontFamily = QStringLiteral("思源黑体 CN");
    original.lineHeight = 1.65;
    original.pageMarginPx = 42;
    original.customCss = QStringLiteral("p { color: #123456; }");
    const AppearanceSettings normalized = original.normalized();

    const QByteArray json = original.toJson();
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QStringLiteral("format")).toString(), QStringLiteral("qingmo-appearance"));
    QCOMPARE(root.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(root.value(QStringLiteral("fontFamily")).toString(), normalized.fontFamily);
    QCOMPARE(root.value(QStringLiteral("lineHeight")).toDouble(), normalized.lineHeight);
    QCOMPARE(root.value(QStringLiteral("pageMarginPx")).toInt(), normalized.pageMarginPx);
    QCOMPARE(root.value(QStringLiteral("customCss")).toString(), normalized.customCss);

    AppearanceSettings loaded;
    QString error = QStringLiteral("旧错误");
    QVERIFY(loaded.fromJson(json, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(loaded, normalized);

    // 未知字段忽略
    QJsonObject withUnknown = root;
    withUnknown.insert(QStringLiteral("futureField"), true);
    withUnknown.insert(QStringLiteral("nested"), QJsonObject{{QStringLiteral("x"), 1}});
    AppearanceSettings ignoredUnknown;
    QVERIFY(ignoredUnknown.fromJson(QJsonDocument(withUnknown).toJson(), &error));
    QCOMPARE(ignoredUnknown, normalized);

    // 字段类型错误/越界逐项回退默认并规范化；自定义 CSS 仍然清洗
    QJsonObject badFields;
    badFields.insert(QStringLiteral("version"), 1);
    badFields.insert(QStringLiteral("fontFamily"), 123);
    badFields.insert(QStringLiteral("lineHeight"), QStringLiteral("1.8"));
    badFields.insert(QStringLiteral("pageMarginPx"), 500);
    badFields.insert(QStringLiteral("customCss"),
                     QStringLiteral("@import url(http://evil); p { color: red; }"));
    AppearanceSettings fallback;
    QVERIFY(fallback.fromJson(QJsonDocument(badFields).toJson(), &error));
    QVERIFY(fallback.fontFamily.isEmpty());
    QCOMPARE(fallback.lineHeight, 0.0);
    QCOMPARE(fallback.pageMarginPx, -1);
    QVERIFY(!fallback.customCss.contains(QStringLiteral("import")));
    QVERIFY(fallback.customCss.contains(QStringLiteral("color: red")));

    QJsonObject numericOutOfRange;
    numericOutOfRange.insert(QStringLiteral("version"), 1);
    numericOutOfRange.insert(QStringLiteral("lineHeight"), 9.0);
    numericOutOfRange.insert(QStringLiteral("pageMarginPx"), 12.5);
    numericOutOfRange.insert(QStringLiteral("customCss"), 42);
    AppearanceSettings numericFallback;
    QVERIFY(numericFallback.fromJson(QJsonDocument(numericOutOfRange).toJson(), &error));
    QCOMPARE(numericFallback.lineHeight, 0.0);
    QCOMPARE(numericFallback.pageMarginPx, -1);
    QVERIFY(numericFallback.customCss.isEmpty());

    QJsonObject hugeCss;
    hugeCss.insert(QStringLiteral("version"), 1);
    hugeCss.insert(QStringLiteral("customCss"), oversizedCss());
    AppearanceSettings hugeFallback;
    QVERIFY(hugeFallback.fromJson(QJsonDocument(hugeCss).toJson(), &error));
    QVERIFY(hugeFallback.customCss.isEmpty());

    // format 缺省时允许，存在但不匹配时报错
    QJsonObject noFormat;
    noFormat.insert(QStringLiteral("version"), 1);
    noFormat.insert(QStringLiteral("fontFamily"), QStringLiteral("思源黑体 CN"));
    AppearanceSettings noFormatSettings;
    QVERIFY(noFormatSettings.fromJson(QJsonDocument(noFormat).toJson(), &error));
    QCOMPARE(noFormatSettings.fontFamily, QStringLiteral("思源黑体 CN"));

    // 损坏/版本不支持/格式不匹配：失败时保持对象原值不变
    AppearanceSettings keep = normalized;
    const AppearanceSettings snapshot = keep;
    const QList<QByteArray> invalidInputs = {
        QByteArray(),
        QByteArray("   "),
        QByteArray("not json"),
        QByteArray("[]"),
        QByteArray("{\"version\":2}"),
        QByteArray("{\"version\":0}"),
        QByteArray("{\"format\":\"qingmo-appearance\"}"),
        QByteArray("{\"version\":\"1\"}"),
        QByteArray("{\"version\":1,\"format\":\"other\"}"),
    };
    for (const QByteArray& input : invalidInputs) {
        error.clear();
        QVERIFY(!keep.fromJson(input, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(keep, snapshot);
    }
}

void TestAppearance::fileAndSettingsPersistence()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    AppearanceSettings s;
    s.fontFamily = QStringLiteral("思源黑体 CN");
    s.lineHeight = 1.8;
    s.pageMarginPx = 36;
    s.customCss = QStringLiteral("p { color: #123456; }");

    const QString nested = temp.filePath(QStringLiteral("sub/dir/appearance.json"));
    QString error = QStringLiteral("旧错误");
    QVERIFY(s.saveToFile(nested, &error));
    QVERIFY(error.isEmpty());
    QVERIFY(QFileInfo::exists(nested));
    const QByteArray saved = readRawFile(nested);
    QVERIFY(saved.contains("qingmo-appearance"));
    QVERIFY(saved.endsWith('\n'));

    AppearanceSettings loaded;
    QVERIFY(loaded.loadFromFile(nested, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(loaded, s.normalized());

    // 保存失败路径：空路径、目标是目录、父路径被普通文件占用
    QVERIFY(!s.saveToFile(QString(), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!s.saveToFile(temp.path(), &error));
    QVERIFY(!error.isEmpty());
    const QString blocker = temp.filePath(QStringLiteral("blocker.json"));
    QVERIFY(writeRawFile(blocker, QByteArray("x")));
    error.clear();
    QVERIFY(!s.saveToFile(blocker + QStringLiteral("/appearance.json"), &error));
    QVERIFY(!error.isEmpty());

    // 读取失败路径：空路径、不存在、目录、损坏、空文件、超大文件
    AppearanceSettings keep = s.normalized();
    const AppearanceSettings snapshot = keep;
    QVERIFY(!keep.loadFromFile(QString(), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!keep.loadFromFile(temp.filePath(QStringLiteral("missing.json")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!keep.loadFromFile(temp.path(), &error));
    QVERIFY(!error.isEmpty());

    const QString corruptPath = temp.filePath(QStringLiteral("corrupt.json"));
    QVERIFY(writeRawFile(corruptPath, QByteArray("{ broken")));
    error.clear();
    QVERIFY(!keep.loadFromFile(corruptPath, &error));
    QVERIFY(!error.isEmpty());
    const QString emptyPath = temp.filePath(QStringLiteral("empty.json"));
    QVERIFY(writeRawFile(emptyPath, QByteArray()));
    QVERIFY(!keep.loadFromFile(emptyPath, &error));
    QVERIFY(!error.isEmpty());
    const QString hugePath = temp.filePath(QStringLiteral("huge.json"));
    QVERIFY(writeRawFile(hugePath,
                         QByteArray(AppearanceSettings::kMaxSettingsFileBytes + 1, 'x')));
    error.clear();
    QVERIFY(!keep.loadFromFile(hugePath, &error));
    QVERIFY(error.contains(QStringLiteral("上限")));
    QCOMPARE(keep, snapshot);

    // QSettings 可注入读写（IniFormat 临时文件）
    const QString iniPath = temp.filePath(QStringLiteral("settings.ini"));
    {
        QSettings settings(iniPath, QSettings::IniFormat);
        s.toSettings(settings);
        settings.sync();
    }
    {
        QSettings settings(iniPath, QSettings::IniFormat);
        AppearanceSettings restored;
        restored.fromSettings(settings);
        QCOMPARE(restored, s.normalized());

        settings.beginGroup(QStringLiteral("appearance"));
        settings.setValue(QStringLiteral("fontFamily"), QStringLiteral("Bad;Name"));
        settings.setValue(QStringLiteral("lineHeight"), QStringLiteral("not-a-number"));
        settings.setValue(QStringLiteral("pageMarginPx"), 999);
        settings.setValue(QStringLiteral("customCss"),
                          QStringLiteral("@import url(http://evil); p { color: red; }"));
        settings.endGroup();
        settings.sync();

        AppearanceSettings sanitized;
        sanitized.fromSettings(settings);
        QVERIFY(sanitized.fontFamily.isEmpty());
        QCOMPARE(sanitized.lineHeight, 0.0);
        QCOMPARE(sanitized.pageMarginPx, -1);
        QVERIFY(!sanitized.customCss.contains(QStringLiteral("import")));
        QVERIFY(sanitized.customCss.contains(QStringLiteral("color: red")));
    }
}

void TestAppearance::appearanceCssAndPageMargin()
{
    const Theme light = makeThemeById(QStringLiteral("simple"));
    const Theme dark = makeThemeById(QStringLiteral("ink"));
    const Theme gongwen = makeThemeById(QStringLiteral("gongwen"));

    // 默认设置：不追加任何 CSS，完全跟随主题；页边距回退调用方主题默认值
    const AppearanceSettings def;
    QVERIFY(appearanceCss(def, light).isEmpty());
    QVERIFY(appearanceCss(def, dark).isEmpty());
    QVERIFY(appearanceCss(def, gongwen).isEmpty());
    QCOMPARE(effectivePageMargin(def, light, 30), 30);
    QCOMPARE(effectivePageMargin(def, dark, 30), 30);
    QCOMPARE(effectivePageMargin(def, gongwen, 30), 30);
    QCOMPARE(effectivePageMargin(def, light, -5), 30);

    // 字体 / 行距 / 页边距
    AppearanceSettings s;
    s.fontFamily = QStringLiteral("思源黑体 CN");
    s.lineHeight = 1.6;
    s.pageMarginPx = 24;
    const QString css = appearanceCss(s, light);
    QVERIFY(css.contains(QStringLiteral("body, p, li, td, th, h1, h2, h3, h4, h5, h6 { font-family: \"思源黑体 CN\"; }")));
    QVERIFY(css.contains(QStringLiteral("body, p, li, td, th { line-height: 160%; }")));
    QVERIFY(css.contains(QStringLiteral("body { padding: 24px; }")));
    QVERIFY(css.contains(QStringLiteral("24px")));
    QVERIFY(css.contains(QStringLiteral("effectivePageMargin")));
    QVERIFY(css.endsWith(QLatin1Char('\n')));
    // 追加规则与亮/暗主题无关（主题基础 CSS 由 Theme::previewCss 提供）
    QCOMPARE(appearanceCss(s, dark), css);
    QCOMPARE(effectivePageMargin(s, light, 30), 24);
    QCOMPARE(effectivePageMargin(s, dark, 30), 24);

    // 行距四舍五入到百分比
    AppearanceSettings lh;
    lh.lineHeight = 1.555;
    QVERIFY(appearanceCss(lh, light).contains(QStringLiteral("line-height: 156%;")));

    // 显式 0 页边距优先于主题默认
    AppearanceSettings zeroMargin;
    zeroMargin.pageMarginPx = 0;
    QVERIFY(appearanceCss(zeroMargin, light).contains(QStringLiteral("body { padding: 0px; }")));
    QCOMPARE(effectivePageMargin(zeroMargin, light, 30), 0);
    AppearanceSettings maxMargin;
    maxMargin.pageMarginPx = 120;
    QCOMPARE(effectivePageMargin(maxMargin, light, 30), 120);

    // 非法页边距回退主题；非法设置整体回退
    AppearanceSettings invalidMargin;
    invalidMargin.pageMarginPx = 999;
    QCOMPARE(effectivePageMargin(invalidMargin, light, 30), 30);
    QVERIFY(appearanceCss(invalidMargin, light).isEmpty());

    AppearanceSettings invalidAll;
    invalidAll.fontFamily = QStringLiteral("Bad;Font");
    invalidAll.lineHeight = 9.0;
    invalidAll.pageMarginPx = 999;
    invalidAll.customCss = oversizedCss();
    QVERIFY(appearanceCss(invalidAll, light).isEmpty());

    // 自定义 CSS：body/html/:root 与前缀选择器转换，普通/类名不误改
    AppearanceSettings custom;
    custom.customCss = QStringLiteral(
        "body { color: #112233; }\n"
        "html { letter-spacing: 0.2px; }\n"
        ":root { word-spacing: 1px; }\n"
        "body p { margin-top: 4px; }\n"
        "body > h1 { color: #445566; }\n"
        ".body, tbody { color: #778899; }\n"
        "body, h2 { font-weight: 600; }\n");
    const QString out = appearanceCss(custom, light);
    QVERIFY(out.contains(QStringLiteral("body, p, li, td, th { color: #112233; }")));
    QVERIFY(out.contains(QStringLiteral("body, p, li, td, th { letter-spacing: 0.2px; }")));
    QVERIFY(out.contains(QStringLiteral("body, p, li, td, th { word-spacing: 1px; }")));
    QVERIFY(out.contains(QStringLiteral("p { margin-top: 4px; }")));
    QVERIFY(out.contains(QStringLiteral("h1 { color: #445566; }")));
    QVERIFY(out.contains(QStringLiteral(".body, tbody { color: #778899; }")));
    QVERIFY(out.contains(QStringLiteral("body, p, li, td, th, h2 { font-weight: 600; }")));
    QVERIFY(!out.contains(QStringLiteral("html {")));
    QVERIFY(!out.contains(QStringLiteral(":root")));
    QVERIFY(!out.contains(QStringLiteral("body p {")));
    QVERIFY(!out.contains(QStringLiteral("body > h1 {")));

    // 自定义 CSS 经安全清洗，且位于生成规则之后可覆盖字体/行距
    AppearanceSettings combined;
    combined.fontFamily = QStringLiteral("DejaVu Sans");
    combined.lineHeight = 1.5;
    combined.customCss = QStringLiteral(
        "p { line-height: 130%; }\n"
        "@import url(http://evil.example/a.css);\n");
    const QString combinedCss = appearanceCss(combined, light);
    QVERIFY(!combinedCss.contains(QStringLiteral("import")));
    QVERIFY(!combinedCss.contains(QStringLiteral("http")));
    const int fontPos = combinedCss.indexOf(QStringLiteral("font-family:"));
    const int linePos = combinedCss.indexOf(QStringLiteral("line-height: 150%;"));
    const int customPos = combinedCss.indexOf(QStringLiteral("p { line-height: 130%; }"));
    QVERIFY(fontPos >= 0);
    QVERIFY(linePos > fontPos);
    QVERIFY(customPos > linePos);

    // 把生成 CSS 交给 QTextDocument 验证核心选择器真实生效
    QTextDocument doc;
    doc.setDefaultStyleSheet(light.previewCss(11) + QLatin1Char('\n') + combinedCss);
    doc.setHtml(renderMarkdownToHtml(QStringLiteral("# 标题\n\n正文段落")));
    QVERIFY(doc.toHtml().contains(QStringLiteral("DejaVu Sans")));
}

void TestAppearance::dialogInitialValues()
{
    const Theme theme = makeThemeById(QStringLiteral("simple"));
    const QString testFont = pickTestFontFamily();

    AppearanceSettings current;
    current.fontFamily = testFont;
    current.lineHeight = 1.75;
    current.pageMarginPx = 40;
    current.customCss = QStringLiteral("p { color: #123456; }");

    AppearanceSettingsDialog dlg(current, theme);
    QCOMPARE(dlg.objectName(), QStringLiteral("AppearanceSettingsDialog"));
    QCOMPARE(dlg.windowTitle(), QStringLiteral("外观高级设置"));
    QVERIFY(dlg.minimumWidth() >= 720);
    QVERIFY(dlg.minimumHeight() >= 560);

    auto* fontCombo = childOf<QFontComboBox>(&dlg, QStringLiteral("AppearanceFontFamilyCombo"));
    auto* fontFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceFontFollowCheck"));
    auto* fontSample = childOf<QLabel>(&dlg, QStringLiteral("AppearanceFontSampleLabel"));
    auto* lineSpin = childOf<QDoubleSpinBox>(&dlg, QStringLiteral("AppearanceLineHeightSpin"));
    auto* lineFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceLineHeightFollowCheck"));
    auto* marginSpin = childOf<QSpinBox>(&dlg, QStringLiteral("AppearancePageMarginSpin"));
    auto* marginFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearancePageMarginFollowCheck"));
    auto* cssEdit = childOf<QPlainTextEdit>(&dlg, QStringLiteral("AppearanceCustomCssEdit"));
    auto* cssMeta = childOf<QLabel>(&dlg, QStringLiteral("AppearanceCssMetaLabel"));
    auto* errorLabel = childOf<QLabel>(&dlg, QStringLiteral("AppearanceValidationLabel"));
    auto* preview = childOf<QTextBrowser>(&dlg, QStringLiteral("AppearancePreviewBrowser"));
    auto* resetBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceResetButton"));
    auto* cancelBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceCancelButton"));
    auto* applyBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceApplyButton"));
    auto* themeBadge = childOf<QLabel>(&dlg, QStringLiteral("AppearanceThemeBadgeLabel"));
    QVERIFY(fontCombo && fontFollow && fontSample && lineSpin && lineFollow && marginSpin
            && marginFollow && cssEdit && cssMeta && errorLabel && preview && resetBtn
            && cancelBtn && applyBtn && themeBadge);

    QVERIFY(fontCombo->isEditable());
    QVERIFY(!fontFollow->isChecked());
    QVERIFY(fontCombo->isEnabled());
    QCOMPARE(fontCombo->currentText(), testFont);
    QVERIFY(!lineFollow->isChecked());
    QCOMPARE(lineSpin->minimum(), AppearanceSettings::kMinLineHeight);
    QCOMPARE(lineSpin->maximum(), AppearanceSettings::kMaxLineHeight);
    QCOMPARE(lineSpin->singleStep(), AppearanceSettings::kLineHeightStep);
    QCOMPARE(lineSpin->value(), 1.75);
    QVERIFY(lineSpin->isEnabled());
    QVERIFY(!marginFollow->isChecked());
    QCOMPARE(marginSpin->minimum(), 0);
    QCOMPARE(marginSpin->maximum(), 120);
    QCOMPARE(marginSpin->value(), 40);
    QVERIFY(marginSpin->isEnabled());
    QCOMPARE(cssEdit->toPlainText(), current.customCss);
    QVERIFY(cssEdit->toPlainText().size() > 0);
    QVERIFY(cssEdit->tabChangesFocus());
    QVERIFY(cssEdit->minimumHeight() >= 128);
    QVERIFY(cssMeta->text().contains(QStringLiteral("64 KiB")));
    QVERIFY(cssMeta->text().contains(QString::number(current.customCss.toUtf8().size())));
    QVERIFY(errorLabel->text().isEmpty());
    QVERIFY(applyBtn->isEnabled());
    QCOMPARE(applyBtn->text(), QStringLiteral("应用"));
    QCOMPARE(resetBtn->text(), QStringLiteral("恢复默认"));
    QCOMPARE(cancelBtn->text(), QStringLiteral("取消"));
    QVERIFY(applyBtn->isDefault());
    QVERIFY(themeBadge->text().contains(theme.name));
    QVERIFY(fontSample->text().contains(testFont));
    QVERIFY(!fontCombo->accessibleName().isEmpty());
    QVERIFY(!fontCombo->toolTip().isEmpty());
    QVERIFY(!cssEdit->accessibleName().isEmpty());
    QVERIFY(!preview->accessibleName().isEmpty());
    QVERIFY(!applyBtn->accessibleName().isEmpty());
    QVERIFY(!lineSpin->accessibleName().isEmpty());
    QVERIFY(!marginSpin->accessibleName().isEmpty());

    // 初始预览已使用当前设置渲染
    QVERIFY(preview->toPlainText().contains(QStringLiteral("青墨外观预览")));
    QVERIFY(preview->toPlainText().contains(QStringLiteral("引用块")));
    QVERIFY(preview->toPlainText().contains(QStringLiteral("无序列表项一")));
    const QString previewCss = preview->document()->defaultStyleSheet();
    QVERIFY(previewCss.contains(QStringLiteral("font-family: \"%1\"").arg(testFont)));
    QVERIFY(previewCss.contains(QStringLiteral("line-height: 175%;")));
    QVERIFY(previewCss.contains(QStringLiteral("color: #123456")));
    QCOMPARE(preview->document()->documentMargin(), 40.0);
    QCOMPARE(dlg.settings(), current.normalized());

    // 默认设置：所有控件跟随主题并禁用，预览回退 30px
    AppearanceSettingsDialog defaultsDlg(AppearanceSettings(), theme);
    auto* dFontFollow = childOf<QCheckBox>(&defaultsDlg, QStringLiteral("AppearanceFontFollowCheck"));
    auto* dFontCombo = childOf<QFontComboBox>(&defaultsDlg, QStringLiteral("AppearanceFontFamilyCombo"));
    auto* dLineFollow = childOf<QCheckBox>(&defaultsDlg, QStringLiteral("AppearanceLineHeightFollowCheck"));
    auto* dLineSpin = childOf<QDoubleSpinBox>(&defaultsDlg, QStringLiteral("AppearanceLineHeightSpin"));
    auto* dMarginFollow = childOf<QCheckBox>(&defaultsDlg, QStringLiteral("AppearancePageMarginFollowCheck"));
    auto* dMarginSpin = childOf<QSpinBox>(&defaultsDlg, QStringLiteral("AppearancePageMarginSpin"));
    auto* dCss = childOf<QPlainTextEdit>(&defaultsDlg, QStringLiteral("AppearanceCustomCssEdit"));
    auto* dPreview = childOf<QTextBrowser>(&defaultsDlg, QStringLiteral("AppearancePreviewBrowser"));
    QVERIFY(dFontFollow && dFontCombo && dLineFollow && dLineSpin && dMarginFollow
            && dMarginSpin && dCss && dPreview);
    QVERIFY(dFontFollow->isChecked());
    QVERIFY(!dFontCombo->isEnabled());
    QVERIFY(dLineFollow->isChecked());
    QVERIFY(!dLineSpin->isEnabled());
    QVERIFY(dMarginFollow->isChecked());
    QVERIFY(!dMarginSpin->isEnabled());
    QVERIFY(dCss->toPlainText().isEmpty());
    QCOMPARE(dPreview->document()->documentMargin(), 30.0);
    QVERIFY(defaultsDlg.settings().isDefault());
}

void TestAppearance::dialogLivePreviewDebounce()
{
    const Theme theme = makeThemeById(QStringLiteral("simple"));
    AppearanceSettingsDialog dlg(AppearanceSettings(), theme);
    dlg.show();
    QCoreApplication::processEvents();

    auto* fontCombo = childOf<QFontComboBox>(&dlg, QStringLiteral("AppearanceFontFamilyCombo"));
    auto* fontFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceFontFollowCheck"));
    auto* fontSample = childOf<QLabel>(&dlg, QStringLiteral("AppearanceFontSampleLabel"));
    auto* lineSpin = childOf<QDoubleSpinBox>(&dlg, QStringLiteral("AppearanceLineHeightSpin"));
    auto* lineFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceLineHeightFollowCheck"));
    auto* marginSpin = childOf<QSpinBox>(&dlg, QStringLiteral("AppearancePageMarginSpin"));
    auto* marginFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearancePageMarginFollowCheck"));
    auto* cssEdit = childOf<QPlainTextEdit>(&dlg, QStringLiteral("AppearanceCustomCssEdit"));
    auto* cssMeta = childOf<QLabel>(&dlg, QStringLiteral("AppearanceCssMetaLabel"));
    auto* preview = childOf<QTextBrowser>(&dlg, QStringLiteral("AppearancePreviewBrowser"));
    QVERIFY(fontCombo && fontFollow && fontSample && lineSpin && lineFollow && marginSpin
            && marginFollow && cssEdit && cssMeta && preview);

    const QString baselineCss = preview->document()->defaultStyleSheet();
    const QString baselineHtml = preview->document()->toHtml();
    QCOMPARE(preview->document()->documentMargin(), 30.0);

    const QString testFont = pickTestFontFamily();
    fontFollow->setChecked(false);
    QVERIFY(fontCombo->isEnabled());
    const int fontIndex = fontCombo->findText(testFont, Qt::MatchExactly);
    QVERIFY(fontIndex >= 0);
    fontCombo->setCurrentIndex(fontIndex);
    QCOMPARE(fontCombo->currentText(), testFont);
    QVERIFY(fontSample->text().contains(testFont));

    lineFollow->setChecked(false);
    QVERIFY(lineSpin->isEnabled());
    lineSpin->setValue(1.8);

    marginFollow->setChecked(false);
    QVERIFY(marginSpin->isEnabled());
    marginSpin->setValue(48);

    const QString customCss = QStringLiteral("p { color: #b42318; }");
    cssEdit->setPlainText(customCss);
    QVERIFY(cssMeta->text().contains(QString::number(customCss.toUtf8().size())));

    // 防抖期间尚未刷新
    QCOMPARE(preview->document()->defaultStyleSheet(), baselineCss);
    // 150ms 后刷新预览（真实反映字体、行距、边距与自定义 CSS）
    QTRY_VERIFY_WITH_TIMEOUT(preview->document()->defaultStyleSheet() != baselineCss, 1500);
    const QString updatedCss = preview->document()->defaultStyleSheet();
    QVERIFY(updatedCss.contains(QStringLiteral("font-family: \"%1\"").arg(testFont)));
    QVERIFY(updatedCss.contains(QStringLiteral("line-height: 180%;")));
    QVERIFY(updatedCss.contains(QStringLiteral("p { color: #b42318; }")));
    QCOMPARE(preview->document()->documentMargin(), 48.0);
    QVERIFY(preview->document()->toHtml() != baselineHtml);
    QVERIFY(preview->toPlainText().contains(QStringLiteral("青墨外观预览")));

    // 行距与边距改动同样触发刷新
    marginSpin->setValue(12);
    QTRY_COMPARE_WITH_TIMEOUT(preview->document()->documentMargin(), 12.0, 1500);
    QVERIFY(preview->document()->defaultStyleSheet().contains(QStringLiteral("body { padding: 12px; }")));

    // 不安全 CSS 提示 + 预览使用清洗结果（等待防抖刷新出现新规则后再检查）
    cssEdit->setPlainText(QStringLiteral("p { color: red; } @import url(http://evil.example/x.css);"));
    QVERIFY(cssMeta->text().contains(QStringLiteral("移除")));
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->defaultStyleSheet().contains(QStringLiteral("color: red")), 1500);
    QVERIFY(!preview->document()->defaultStyleSheet().contains(QStringLiteral("import")));
    QVERIFY(!preview->document()->defaultStyleSheet().contains(QStringLiteral("http")));

    // 跟随主题后的禁用状态与恢复自定义字体
    fontFollow->setChecked(true);
    QVERIFY(!fontCombo->isEnabled());
    QVERIFY(fontCombo->currentText().contains(themeBodyFontFamily(theme)));
    fontFollow->setChecked(false);
    QVERIFY(fontCombo->isEnabled());
    QCOMPARE(fontCombo->currentText(), testFont);
}

void TestAppearance::dialogResetApplyCancelKeyboard()
{
    const Theme theme = makeThemeById(QStringLiteral("ink"));
    AppearanceSettingsDialog dlg(AppearanceSettings(), theme);
    dlg.show();
    QCoreApplication::processEvents();

    auto* fontCombo = childOf<QFontComboBox>(&dlg, QStringLiteral("AppearanceFontFamilyCombo"));
    auto* fontFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceFontFollowCheck"));
    auto* lineSpin = childOf<QDoubleSpinBox>(&dlg, QStringLiteral("AppearanceLineHeightSpin"));
    auto* lineFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceLineHeightFollowCheck"));
    auto* marginSpin = childOf<QSpinBox>(&dlg, QStringLiteral("AppearancePageMarginSpin"));
    auto* marginFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearancePageMarginFollowCheck"));
    auto* cssEdit = childOf<QPlainTextEdit>(&dlg, QStringLiteral("AppearanceCustomCssEdit"));
    auto* errorLabel = childOf<QLabel>(&dlg, QStringLiteral("AppearanceValidationLabel"));
    auto* resetBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceResetButton"));
    auto* cancelBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceCancelButton"));
    auto* applyBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceApplyButton"));
    QVERIFY(fontCombo && fontFollow && lineSpin && lineFollow && marginSpin && marginFollow
            && cssEdit && errorLabel && resetBtn && cancelBtn && applyBtn);

    // 修改控件后恢复默认
    fontFollow->setChecked(false);
    fontCombo->setEditText(QStringLiteral("DejaVu Sans"));
    lineFollow->setChecked(false);
    lineSpin->setValue(2.0);
    marginFollow->setChecked(false);
    marginSpin->setValue(60);
    cssEdit->setPlainText(QStringLiteral("p { color: red; }"));
    QTest::mouseClick(resetBtn, Qt::LeftButton);
    QVERIFY(fontFollow->isChecked());
    QVERIFY(!fontCombo->isEnabled());
    QVERIFY(lineFollow->isChecked());
    QVERIFY(!lineSpin->isEnabled());
    QVERIFY(marginFollow->isChecked());
    QVERIFY(!marginSpin->isEnabled());
    QVERIFY(cssEdit->toPlainText().isEmpty());
    QVERIFY(dlg.settings().isDefault());
    QVERIFY(errorLabel->text().isEmpty());

    // 填写合法设置并应用：信号携带校验/规范化后的设置
    fontFollow->setChecked(false);
    fontCombo->setEditText(QStringLiteral("DejaVu Sans"));
    lineFollow->setChecked(false);
    lineSpin->setValue(1.85);
    marginFollow->setChecked(false);
    marginSpin->setValue(42);
    cssEdit->setPlainText(
        QStringLiteral("p { color: #123456; } @import url(http://evil.example/a.css);"));
    QVERIFY(applyBtn->isEnabled());

    QSignalSpy spy(&dlg, &AppearanceSettingsDialog::settingsApplied);
    QTest::mouseClick(applyBtn, Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    const AppearanceSettings applied = spy.at(0).at(0).value<AppearanceSettings>();
    QCOMPARE(applied.fontFamily, QStringLiteral("DejaVu Sans"));
    QCOMPARE(applied.lineHeight, 1.85);
    QCOMPARE(applied.pageMarginPx, 42);
    QVERIFY(!applied.customCss.contains(QStringLiteral("import")));
    QVERIFY(applied.customCss.contains(QStringLiteral("color: #123456")));
    QCOMPARE(applied, dlg.settings());
    QVERIFY(applied.validate());
    QCOMPARE(dlg.result(), int(QDialog::Accepted));
    QVERIFY(!dlg.isVisible());

    // 取消按钮
    AppearanceSettingsDialog cancelDlg(AppearanceSettings(), theme);
    cancelDlg.show();
    QCoreApplication::processEvents();
    QSignalSpy cancelSpy(&cancelDlg, &AppearanceSettingsDialog::settingsApplied);
    auto* cancelButton = childOf<QPushButton>(&cancelDlg, QStringLiteral("AppearanceCancelButton"));
    QVERIFY(cancelButton);
    QTest::mouseClick(cancelButton, Qt::LeftButton);
    QCOMPARE(cancelSpy.count(), 0);
    QCOMPARE(cancelDlg.result(), int(QDialog::Rejected));
    QVERIFY(!cancelDlg.isVisible());

    // Esc 取消（即使已编辑内容）
    AppearanceSettingsDialog escDlg(AppearanceSettings(), theme);
    escDlg.show();
    QCoreApplication::processEvents();
    auto* escEdit = childOf<QPlainTextEdit>(&escDlg, QStringLiteral("AppearanceCustomCssEdit"));
    QVERIFY(escEdit);
    escEdit->setPlainText(QStringLiteral("p { color: red; }"));
    QSignalSpy escSpy(&escDlg, &AppearanceSettingsDialog::settingsApplied);
    QTest::keyClick(&escDlg, Qt::Key_Escape);
    QCOMPARE(escSpy.count(), 0);
    QCOMPARE(escDlg.result(), int(QDialog::Rejected));
    QVERIFY(!escDlg.isVisible());

    // Enter 触发默认按钮「应用」
    AppearanceSettingsDialog enterDlg(AppearanceSettings(), theme);
    enterDlg.show();
    QCoreApplication::processEvents();
    auto* enterFontFollow =
        childOf<QCheckBox>(&enterDlg, QStringLiteral("AppearanceFontFollowCheck"));
    QVERIFY(enterFontFollow);
    enterFontFollow->setFocus();
    QTest::keyClick(&enterDlg, Qt::Key_Return);
    QCOMPARE(enterDlg.result(), int(QDialog::Accepted));
    QVERIFY(!enterDlg.isVisible());
}

void TestAppearance::dialogValidationBlocksOversizeCss()
{
    const Theme theme = makeThemeById(QStringLiteral("simple"));
    AppearanceSettingsDialog dlg(AppearanceSettings(), theme);
    dlg.show();
    QCoreApplication::processEvents();

    auto* fontCombo = childOf<QFontComboBox>(&dlg, QStringLiteral("AppearanceFontFamilyCombo"));
    auto* fontFollow = childOf<QCheckBox>(&dlg, QStringLiteral("AppearanceFontFollowCheck"));
    auto* cssEdit = childOf<QPlainTextEdit>(&dlg, QStringLiteral("AppearanceCustomCssEdit"));
    auto* cssMeta = childOf<QLabel>(&dlg, QStringLiteral("AppearanceCssMetaLabel"));
    auto* errorLabel = childOf<QLabel>(&dlg, QStringLiteral("AppearanceValidationLabel"));
    auto* applyBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceApplyButton"));
    QVERIFY(fontCombo && fontFollow && cssEdit && cssMeta && errorLabel && applyBtn);
    QSignalSpy spy(&dlg, &AppearanceSettingsDialog::settingsApplied);
    QVERIFY(applyBtn->isEnabled());

    // 未勾选跟随但清空字体：中文错误、禁用应用、阻止关闭
    fontFollow->setChecked(false);
    fontCombo->setEditText(QString());
    QVERIFY(!applyBtn->isEnabled());
    QVERIFY(errorLabel->text().contains(QStringLiteral("正文字体")));
    QVERIFY(errorLabel->isVisible());
    dlg.accept();
    QCOMPARE(spy.count(), 0);
    QVERIFY(dlg.isVisible());

    // 非法字体字符
    fontCombo->setEditText(QStringLiteral("Bad;Font"));
    QVERIFY(!applyBtn->isEnabled());
    QVERIFY(errorLabel->text().contains(QStringLiteral("字体族")));
    dlg.accept();
    QCOMPARE(spy.count(), 0);
    QVERIFY(dlg.isVisible());

    // 修复字体
    fontCombo->setEditText(QStringLiteral("DejaVu Sans"));
    QVERIFY(applyBtn->isEnabled());
    QVERIFY(errorLabel->text().isEmpty());
    QVERIFY(errorLabel->isHidden());

    // CSS 超限：提示、禁用应用、阻止 accept/Enter
    const QString huge = oversizedCss();
    QVERIFY(huge.toUtf8().size() > AppearanceSettings::kCssMaxBytes);
    cssEdit->setPlainText(huge);
    QVERIFY(!applyBtn->isEnabled());
    QVERIFY(errorLabel->text().contains(QStringLiteral("64 KiB"))
            || errorLabel->text().contains(QStringLiteral("上限")));
    QVERIFY(errorLabel->isVisible());
    QVERIFY(cssMeta->text().contains(QStringLiteral("64 KiB")));
    QVERIFY(cssMeta->text().contains(QStringLiteral("超出上限")));
    QCOMPARE(cssMeta->property("tone").toString(), QStringLiteral("error"));

    dlg.accept();
    QCOMPARE(spy.count(), 0);
    QVERIFY(dlg.isVisible());
    QTest::keyClick(&dlg, Qt::Key_Return);
    QCOMPARE(spy.count(), 0);
    QVERIFY(dlg.isVisible());

    // 删减后恢复可应用
    cssEdit->setPlainText(QStringLiteral("p { color: #123456; }"));
    QVERIFY(applyBtn->isEnabled());
    QVERIFY(errorLabel->text().isEmpty());
    QVERIFY(cssMeta->property("tone").toString().isEmpty());
    dlg.accept();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(dlg.result(), int(QDialog::Accepted));
    const AppearanceSettings applied = spy.at(0).at(0).value<AppearanceSettings>();
    QCOMPARE(applied.customCss, QStringLiteral("p { color: #123456; }"));
}

void TestAppearance::dialogThemeSwitchingAndScreenshots()
{
    const Theme light = makeThemeById(QStringLiteral("simple"));
    const Theme dark = makeThemeById(QStringLiteral("ink"));
    const QString testFont = pickTestFontFamily();

    AppearanceSettings sample;
    sample.fontFamily = testFont;
    sample.lineHeight = 1.7;
    sample.pageMarginPx = 36;
    sample.customCss = QStringLiteral("p { color: #123456; }\nblockquote { letter-spacing: 0.2px; }");

    AppearanceSettingsDialog dlg(sample, light);
    dlg.show();
    QCoreApplication::processEvents();
    QVERIFY(dlg.width() >= 720);
    QVERIFY(dlg.height() >= 560);
    QCOMPARE(dlg.theme().id, light.id);

    auto* fontCombo = childOf<QFontComboBox>(&dlg, QStringLiteral("AppearanceFontFamilyCombo"));
    auto* preview = childOf<QTextBrowser>(&dlg, QStringLiteral("AppearancePreviewBrowser"));
    auto* applyBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceApplyButton"));
    auto* cancelBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceCancelButton"));
    auto* resetBtn = childOf<QPushButton>(&dlg, QStringLiteral("AppearanceResetButton"));
    auto* cssEdit = childOf<QPlainTextEdit>(&dlg, QStringLiteral("AppearanceCustomCssEdit"));
    auto* cssMeta = childOf<QLabel>(&dlg, QStringLiteral("AppearanceCssMetaLabel"));
    auto* previewNote = childOf<QLabel>(&dlg, QStringLiteral("AppearancePreviewNoteLabel"));
    auto* badge = childOf<QLabel>(&dlg, QStringLiteral("AppearanceThemeBadgeLabel"));
    auto* scroll = childOf<QScrollArea>(&dlg, QStringLiteral("AppearanceScrollArea"));
    QVERIFY(fontCombo && preview && applyBtn && cancelBtn && resetBtn && cssEdit && cssMeta
            && previewNote && badge && scroll);
    QVERIFY(scroll->widgetResizable());
    QCOMPARE(scroll->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);

    // 主题 token 与样式表（亮色）
    QCOMPARE(dlg.palette().color(QPalette::Window), light.windowBg);
    QVERIFY(dlg.styleSheet().contains(light.windowBg.name()));
    QVERIFY(dlg.styleSheet().contains(QStringLiteral("QDialog#AppearanceSettingsDialog")));
    QVERIFY(dlg.styleSheet().contains(QStringLiteral("QPushButton#AppearanceApplyButton")));
    QVERIFY(badge->text().contains(light.name));
    QCOMPARE(preview->palette().color(QPalette::Base), light.previewBg);
    QVERIFY(preview->document()->defaultStyleSheet().contains(QStringLiteral("line-height: 170%;")));

    // 无障碍对比度：正文/次要文字、主按钮文字与错误色均满足 WCAG AA
    QVERIFY(contrastRatio(light.text, light.windowBg) >= 4.5);
    QVERIFY(contrastRatio(light.muted, light.windowBg) >= 4.5);
    QVERIFY(bestAccentTextContrast(light) >= 4.5);
    const QColor lightError = ensureContrast(
        ensureContrast(light.dark ? QColor(QStringLiteral("#F29B95")) : QColor(QStringLiteral("#B42318")),
                       light.windowBg, 4.5),
        light.panelBg, 4.5);
    QVERIFY(contrastRatio(lightError, light.windowBg) >= 4.5);
    QVERIFY(dlg.styleSheet().contains(lightError.name()));
    QVERIFY(fontCombo->isVisible());
    QVERIFY(preview->isVisible());
    QVERIFY(cssEdit->isVisible());
    QVERIFY(applyBtn->isVisible());
    QVERIFY(cancelBtn->isVisible());
    QVERIFY(resetBtn->isVisible());

    // 默认窗口尺寸下关键控件不被裁切
    const auto insideDialog = [&dlg](QWidget* w) {
        const QRect rect(w->mapTo(&dlg, QPoint(0, 0)), w->size());
        return dlg.rect().contains(rect);
    };
    QVERIFY(insideDialog(fontCombo));
    QVERIFY(insideDialog(cssEdit));
    QVERIFY(insideDialog(cssMeta));
    QVERIFY(insideDialog(preview));
    QVERIFY(insideDialog(previewNote));
    QVERIFY(insideDialog(applyBtn));
    QVERIFY(insideDialog(cancelBtn));
    QVERIFY(insideDialog(resetBtn));

    // 保存亮色截图
    QVERIFY(saveShot(dlg, QStringLiteral("light.png")));

    // 切换暗色主题：局部样式表、调色板、徽标与预览全部重绘
    dlg.setTheme(dark);
    QCoreApplication::processEvents();
    QCOMPARE(dlg.theme().id, dark.id);
    QCOMPARE(dlg.palette().color(QPalette::Window), dark.windowBg);
    QVERIFY(dlg.styleSheet().contains(dark.windowBg.name()));
    QVERIFY(dlg.styleSheet().contains(dark.previewBg.name()));
    QVERIFY(!dlg.styleSheet().contains(light.windowBg.name()));
    QVERIFY(badge->text().contains(dark.name));
    QCOMPARE(preview->palette().color(QPalette::Base), dark.previewBg);
    QCOMPARE(preview->palette().color(QPalette::Text), dark.previewText);
    QVERIFY(preview->document()->defaultStyleSheet().contains(dark.previewText.name()));
    QVERIFY(preview->document()->defaultStyleSheet().contains(QStringLiteral("line-height: 170%;")));
    QVERIFY(preview->document()->defaultStyleSheet().contains(QStringLiteral("letter-spacing: 0.2px")));
    QVERIFY(contrastRatio(dark.text, dark.windowBg) >= 4.5);
    QVERIFY(contrastRatio(dark.muted, dark.windowBg) >= 4.5);
    QVERIFY(bestAccentTextContrast(dark) >= 4.5);
    const QColor darkError = ensureContrast(
        ensureContrast(dark.dark ? QColor(QStringLiteral("#F29B95")) : QColor(QStringLiteral("#B42318")),
                       dark.windowBg, 4.5),
        dark.panelBg, 4.5);
    QVERIFY(contrastRatio(darkError, dark.windowBg) >= 4.5);
    QVERIFY(dlg.styleSheet().contains(darkError.name()));

    // 保存暗色截图
    QVERIFY(saveShot(dlg, QStringLiteral("dark.png")));

    // 最小尺寸 720×560：按钮不裁切，内容区可滚动
    dlg.resize(720, 560);
    QCoreApplication::processEvents();
    QVERIFY(dlg.width() >= 720);
    QVERIFY(dlg.height() >= 560);
    QVERIFY(insideDialog(applyBtn));
    QVERIFY(insideDialog(cancelBtn));
    QVERIFY(insideDialog(resetBtn));
    QVERIFY(!scroll->horizontalScrollBar()->isVisible());
}

QTEST_MAIN(TestAppearance)
#include "test_appearance.moc"
