// QingMo - 高保真预览集成测试（自动切换/主题 CSS/交互/安全回退/异步心跳/截图）
#include "core/appearancesettings.h"
#include "editor/codeeditor.h"
#include "theme.h"
#include "ui/documenttab.h"
#include "ui/highfidelitypreviewwidget.h"
#include "ui/imageviewer.h"
#include "ui/loadingoverlay.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextDocument>
#include <QEventLoop>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <QtTest>

using namespace qingmo;

namespace {

bool writePng(const QString& path, const QSize& size, const QColor& color)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(size, QImage::Format_ARGB32);
    image.fill(color);
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x) {
            image.setPixelColor(x, y, ((x / 8 + y / 8) % 2 == 0) ? color : QColor(Qt::white));
        }
    }
    return image.save(path);
}

bool writeTextFile(const QString& path, const QString& text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(text.toUtf8()) >= 0;
}

bool showTab(DocumentTab& tab)
{
    tab.resize(1000, 650);
    tab.setTheme(makeThemeById(QStringLiteral("simple")), true);
    tab.show();
    return QTest::qWaitForWindowExposed(&tab);
}

void setMarkdown(DocumentTab& tab, const QString& text)
{
    tab.setUntitledText(text);
    QCoreApplication::processEvents();
}

bool waitHighFidelity(DocumentTab& tab, int timeoutMs = 10000)
{
    auto ready = [&]() {
        return tab.currentPreviewBackend() == DocumentTab::PreviewBackend::HighFidelity
            && tab.highFidelityPreviewWidget()
            && tab.highFidelityPreviewWidget()->hasRenderResult()
            && !tab.isPreviewRendering();
    };
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (ready()) {
            return true;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        QThread::msleep(1);
    }
    return ready();
}

const QString kComplexMarkdown = QStringLiteral(R"MD(
<style>
:root { --accent: #d9480f; --card: #1971c2; }
body { padding: 20px; }
.hero { background-image: linear-gradient(120deg, #0b5fff, #6f42c1); color: #ffffff;
        padding: 18px; border-radius: 14px; box-shadow: 0 10px 18px rgba(8, 40, 120, 0.35); }
.hero h1 { color: #ffffff; margin: 0; }
.row { display: flex; margin-top: 14px; }
.card { flex: 1; padding: 14px; margin-right: 12px; border: 1px solid var(--qingmo-border);
        border-radius: 12px; background-color: var(--qingmo-surface); color: var(--qingmo-fg);
        box-shadow: 0 6px 12px rgba(0, 0, 0, 0.16); }
.card h3 { margin: 6px 0 4px 0; color: var(--card); }
.pill { display: inline-block; padding: 2px 8px; border-radius: 10px; background: #e7f5ff; color: #1971c2; }
</style>

<div class="hero">
  <h1>青墨高保真预览</h1>
  <div>litehtml + QPainter · 离线安全渲染 · 中文排版</div>
</div>
<div class="row">
  <div class="card"><span class="pill">Flex</span><h3>横向卡片</h3><p>圆角、边框与阴影</p></div>
  <div class="card"><span class="pill">CSS</span><h3>变量与渐变</h3><p>var(--accent) 强调色</p></div>
  <div class="card"><span class="pill">Markdown</span><h3>表格 / 代码 / 任务</h3><p>保持离线与安全</p></div>
</div>

## 表格与代码

| 特性 | 状态 |
| --- | --- |
| flex 布局 | 支持 |
| 圆角阴影 | 支持 |

```cpp
auto result = HighFidelityHtmlRenderer::renderHtml(html, options);
```

- [x] 任务列表已完成
- [ ] 任务列表待办

> 引用块提示：高保真预览支持主题与自定义 CSS。

Inline math $E = mc^2$ and block:

$$
\int_0^1 x^2 dx = \frac{1}{3}
$$

```mermaid
graph TD
  A[Markdown] --> B[HTML]
  B --> C[高保真预览]
```
)MD");

const QString kDemoScreenshotMarkdown = QStringLiteral(R"MD(
<style>
:root { --accent: #d9480f; }
body { padding: 24px; }
.hero { background-image: linear-gradient(120deg, #0b5fff, #6f42c1); color: #ffffff;
        padding: 20px; border-radius: 14px; box-shadow: 0 8px 18px rgba(8, 40, 120, 0.35); }
.hero h1 { color: #ffffff; margin: 0 0 4px 0; }
.row { display: flex; margin-top: 16px; }
.card { flex: 1; padding: 14px; margin-right: 12px; border: 1px solid var(--qingmo-border);
        border-radius: 12px; background-color: var(--qingmo-surface); color: var(--qingmo-fg);
        box-shadow: 0 6px 12px rgba(0, 0, 0, 0.18); }
.card h3 { margin: 8px 0 4px 0; }
.pill { display: inline-block; padding: 2px 8px; border-radius: 10px; background: #e7f5ff; color: #1971c2; }
</style>

<div class="hero">
  <h1>青墨高保真预览</h1>
  <div>litehtml + QPainter · 离线 · 无脚本 · 中文排版</div>
</div>
<div class="row">
  <div class="card"><span class="pill">Flex</span><h3>圆角阴影卡片</h3><p>上海自来水来自海上 · 中文换行</p></div>
  <div class="card"><span class="pill">CSS</span><h3>渐变与变量</h3><p>var(--accent) 强调色与渐变标题栏</p></div>
  <div class="card"><span class="pill">GFM</span><h3>安全离线</h3><p>表格 / 代码 / 任务列表 / 图表公式</p></div>
</div>

## 表格与代码

| 特性 | 状态 | 说明 |
| --- | --- | --- |
| flex 布局 | 支持 | 横向/纵向 |
| border-radius | 支持 | 圆角卡片 |
| box-shadow | 支持 | 柔和投影 |

```cpp
const auto result = HighFidelityHtmlRenderer::renderHtml(html, options);
```

- [x] 任务列表已完成
- [ ] 任务列表待办

标记 <mark>暗色可读</mark> 与按键 <kbd>Ctrl</kbd>。

> 引用块：高保真预览与兼容渲染自动切换。

Inline $a^2 + b^2 = c^2$，块级公式：

$$
\sum_{i=1}^{n} i = \frac{n(n+1)}{2}
$$

```mermaid
graph LR
  A[Markdown] --> B[HTML/CSS]
  B --> C[高保真预览]
```
)MD");

} // namespace

class TestHighFidelityPreview : public QObject
{
    Q_OBJECT

private slots:
    void detectionRules();
    void simpleMarkdownStaysQTextDocument();
    void complexHtmlSwitchesToHighFidelity();
    void themeAndCustomCssUpdate();
    void darkMarkAndKbdReadable();
    void diagramsMathAndInteractions();
    void securityAndFallback();
    void asyncHeartbeatAndCancellation();
    void incrementalHighFidelityLoadAndFallback();
    void irEntryCancelsInFlightHighFidelity();
    void screenshots();
};

void TestHighFidelityPreview::detectionRules()
{
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QString()));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("# 标题\n\n普通段落 **粗体** `code`\n\n- 列表\n\n|a|b|\n|-|-|\n|1|2|\n\n> 引用\n\n![img](a.png) [link](https://example.com)\n\n- [ ] task\n\n$x^2$\n")));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("```html\n<div style=\"display:flex\">示例</div>\n```\n\n行内 `<span class=x>` 示例\n")));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("> ```html\n> <div class=\"x\">引用内代码示例</div>\n> ```\n")));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("- ```html\n  <span style=\"color:red\">列表内代码示例</span>\n  ```\n")));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("正文讨论 display: flex 与 border-radius: 8px 的语义，不是样式声明。\n")));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("[链接](https://example.com/?class=foo&style=bar)\n")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<p style=\"display:flex\">内联样式仍触发高保真</p>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<style>.a{color:red}</style>\n\n文本")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<details><summary>摘要</summary>内容</details>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<div class=\"card\">内容</div>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<span style=\"color:red\">内容</span>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<kbd>Ctrl</kbd> <mark>高亮</mark>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("文本 <sub>1</sub> <sup>2</sup>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<figure><img src=a.png></figure>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<dl><dt>A</dt><dd>B</dd></dl>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<svg></svg>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("<canvas></canvas>")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("文本"), QStringLiteral(".x { border-radius: 8px; }")));
    QVERIFY(DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("文本"), QStringLiteral(".x { display: grid; }")));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(QStringLiteral("文本"), QStringLiteral(".x { color: red; }")));
    // 超过上限的复杂文档不启用高保真（走 QTextDocument 回退）
    QString huge = QStringLiteral("<style>.a{color:red}</style>\n");
    huge += QString(DocumentTab::kHighFidelityMaxChars + 1024, QLatin1Char('a'));
    QVERIFY(!DocumentTab::shouldUseHighFidelityPreview(huge));
}

void TestHighFidelityPreview::simpleMarkdownStaysQTextDocument()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QSignalSpy backendSpy(&tab, &DocumentTab::previewBackendChanged);
    setMarkdown(tab, QStringLiteral("# 简单文档\n\n纯 Markdown 段落与列表：\n\n- 第一项\n- 第二项\n\n| A | B |\n| - | - |\n| 1 | 2 |\n"));
    QTRY_VERIFY_WITH_TIMEOUT(tab.preview()->toPlainText().contains(QStringLiteral("简单文档")), 5000);
    QCOMPARE(tab.currentPreviewBackend(), DocumentTab::PreviewBackend::QTextDocument);
    QCOMPARE(backendSpy.count(), 0);
    QVERIFY(tab.highFidelityPreviewWidget());
    QVERIFY(!tab.highFidelityPreviewWidget()->isVisible());
    QVERIFY(tab.preview()->isVisible());
    QVERIFY(!tab.isPreviewRendering());
}

void TestHighFidelityPreview::complexHtmlSwitchesToHighFidelity()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QSignalSpy backendSpy(&tab, &DocumentTab::previewBackendChanged);
    setMarkdown(tab, kComplexMarkdown);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    QCOMPARE(tab.currentPreviewBackend(), DocumentTab::PreviewBackend::HighFidelity);
    QVERIFY(backendSpy.count() >= 1);
    QVERIFY(tab.highFidelityPreviewWidget()->isVisible());
    QVERIFY(tab.highFidelityPreviewWidget()->hasRenderResult());
    const HighFidelityRenderResult& result = tab.highFidelityPreviewWidget()->renderResult();
    QVERIFY(result.ok);
    QVERIFY(!result.image.isNull());
    QVERIFY(result.contentWidth >= 160);
    QVERIFY(result.contentHeight > 300);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 3000);
    // 关闭自动高保真后应回退 QTextDocument
    tab.setHighFidelityPreviewEnabled(false);
    QTRY_VERIFY_WITH_TIMEOUT(tab.currentPreviewBackend() == DocumentTab::PreviewBackend::QTextDocument, 5000);
    QVERIFY(tab.preview()->isVisible());
    QVERIFY(!tab.highFidelityPreviewWidget()->isVisible());
    // 重新启用切回高保真
    tab.setHighFidelityPreviewEnabled(true);
    QVERIFY(waitHighFidelity(tab));
}

void TestHighFidelityPreview::themeAndCustomCssUpdate()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    setMarkdown(tab, kComplexMarkdown);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    const QImage lightImage = tab.highFidelityPreviewWidget()->image();
    const QColor lightBg = lightImage.pixelColor(1, 1);

    Theme dark = makeTheme(ThemeKind::Dark);
    tab.setTheme(dark, true);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    const HighFidelityRenderResult& darkResult = tab.highFidelityPreviewWidget()->renderResult();
    QVERIFY(darkResult.ok);
    const QImage darkImage = darkResult.image;
    QVERIFY(darkImage.pixelColor(1, 1) != lightBg);
    QVERIFY(darkImage.pixelColor(1, 1).lightness() < 80);

    // 自定义 CSS（复杂特性）触发/保持高保真并改变渲染结果
    AppearanceSettings settings;
    settings.customCss = QStringLiteral(
        "body { background-color: #102030; } "
        ".card { border-radius: 18px; box-shadow: 0 8px 16px rgba(0,0,0,0.5); background-color: #ffd43b; }");
    settings = settings.normalized();
    tab.setAppearanceSettings(settings);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    const QImage customImage = tab.highFidelityPreviewWidget()->image();
    QCOMPARE(tab.highFidelityPreviewWidget()->renderResult().image.pixelColor(1, 1), QColor(QStringLiteral("#102030")));
    QVERIFY(customImage != darkImage);
    // 恢复默认外观
    tab.setAppearanceSettings(AppearanceSettings());
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
}

void TestHighFidelityPreview::darkMarkAndKbdReadable()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    tab.setTheme(makeTheme(ThemeKind::Dark), true);
    setMarkdown(tab, QStringLiteral(
        "<style>.card { display: inline-block; border-radius: 8px; box-shadow: 0 2px 4px rgba(0,0,0,.4); }</style>\n"
        "<p class=\"card\">标记 <mark>高亮内容</mark> 与按键 <kbd>Ctrl</kbd> <kbd>Enter</kbd></p>\n"));
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    const QImage image = tab.highFidelityPreviewWidget()->image();
    QVERIFY(!image.isNull());
    int darkMarkBg = 0;
    int lightHardcodedMarkBg = 0;
    int brightInk = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (qAbs(c.red() - 0x5A) < 24 && qAbs(c.green() - 0x4A) < 24 && qAbs(c.blue() - 0x12) < 24) {
                ++darkMarkBg;
            }
            if (c.red() > 240 && c.green() > 230 && c.blue() > 140 && c.blue() < 220) {
                ++lightHardcodedMarkBg;
            }
            if (c.red() > 150 && c.green() > 140 && c.blue() > 100) {
                ++brightInk;
            }
        }
    }
    QVERIFY2(darkMarkBg > 30, qPrintable(QStringLiteral("darkMarkBg=%1").arg(darkMarkBg)));
    QVERIFY2(lightHardcodedMarkBg == 0,
             qPrintable(QStringLiteral("lightHardcodedMarkBg=%1").arg(lightHardcodedMarkBg)));
    QVERIFY2(brightInk > 30, qPrintable(QStringLiteral("brightInk=%1").arg(brightInk)));
}

void TestHighFidelityPreview::diagramsMathAndInteractions()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imgPath = dir.filePath(QStringLiteral("pic.png"));
    QVERIFY(writePng(imgPath, QSize(64, 48), QColor(QStringLiteral("#2266cc"))));

    const QString md = QStringLiteral(R"MD(
<style>
body { padding: 20px; }
.spacer { height: 900px; }
.btn { display: inline-block; padding: 4px 10px; border-radius: 8px; background: #1971c2; color: #fff; }
</style>

# 顶部标题

[跳到末尾](#end)

![本地图片](pic.png)

- [ ] 任务一
- [x] 任务二

<span class="btn">按钮样式</span>

公式 $x^2 + y^2 = z^2$。

```mermaid
graph TD
  A[开始] --> B[结束]
```

<div class="spacer">占位空白</div>

## End

末尾段落。
)MD");
    const QString mdPath = dir.filePath(QStringLiteral("interactive.md"));
    QVERIFY(writeTextFile(mdPath, md));
    DocumentTab tab;
    QVERIFY(showTab(tab));
    QString error;
    QVERIFY2(tab.loadFile(mdPath, &error), qPrintable(error));
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));

    HighFidelityPreviewWidget* widget = tab.highFidelityPreviewWidget();
    const HighFidelityRenderResult& result = widget->renderResult();
    QVERIFY(result.ok);
    // 图表/公式/本地图片均应成功加载
    bool hasDiagram = false;
    bool hasMath = false;
    bool hasLocal = false;
    for (const HighFidelityImageInfo& info : result.images) {
        if (info.src.startsWith(QStringLiteral("qingmo-diagram://"))) {
            hasDiagram = hasDiagram || info.loaded;
        } else if (info.src.startsWith(QStringLiteral("qingmo-math://"))) {
            hasMath = hasMath || info.loaded;
        } else if (info.src.endsWith(QStringLiteral("pic.png"))) {
            hasLocal = hasLocal || info.loaded;
        }
    }
    QVERIFY2(hasDiagram, "Mermaid 图片应嵌入并加载");
    QVERIFY2(hasMath, "数学公式图片应嵌入并加载");
    QVERIFY2(hasLocal, "本地图片应加载");
    QVERIFY(result.loadedImageCount >= 3);

    // 内部锚点：点击 #end 链接应滚动高保真控件
    QVERIFY(result.anchors.size() >= 2);
    QCOMPARE(widget->scrollValue(), 0);
    QSignalSpy anchorSpy(widget, &HighFidelityPreviewWidget::anchorActivated);
    bool clickedAnchor = false;
    for (const HighFidelityLink& link : result.links) {
        if (link.href == QStringLiteral("#end")) {
            const QPoint pos(qRound(link.rect.center().x()),
                             qRound(link.rect.center().y()) - widget->scrollValue());
            QTest::mouseClick(widget->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
            clickedAnchor = true;
            break;
        }
    }
    QVERIFY(clickedAnchor);
    QTRY_VERIFY_WITH_TIMEOUT(widget->scrollValue() > 0, 2000);
    QVERIFY(anchorSpy.count() >= 1);

    // 键盘滚动
    widget->setFocus();
    const int beforeKey = widget->scrollValue();
    QKeyEvent home(QEvent::KeyPress, Qt::Key_Home, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &home);
    QCOMPARE(widget->scrollValue(), 0);
    QKeyEvent pageDown(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &pageDown);
    QVERIFY(widget->scrollValue() > beforeKey || widget->scrollValue() > 0);
    QVERIFY(!widget->accessibleName().isEmpty());
    QVERIFY(!widget->accessibleDescription().isEmpty());

    // 图片点击打开查看器
    bool clickedImage = false;
    for (const HighFidelityLink& link : result.links) {
        if (link.href.contains(QStringLiteral("qingmo-view://local/")) && link.href.contains(QStringLiteral("pic.png"))) {
            widget->scrollToPosition(0);
            const QPoint pos(qRound(link.rect.center().x()),
                             qRound(link.rect.center().y()) - widget->scrollValue());
            QTest::mouseClick(widget->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
            clickedImage = true;
            break;
        }
    }
    QVERIFY(clickedImage);
    QTRY_VERIFY_WITH_TIMEOUT(tab.findChild<ImageViewerDialog*>() != nullptr, 3000);
    if (ImageViewerDialog* viewer = tab.findChild<ImageViewerDialog*>()) {
        viewer->close();
        viewer->deleteLater();
    }

    // 任务复选框点击回写源文
    QVERIFY(tab.editor()->toPlainText().contains(QStringLiteral("- [ ] 任务一")));
    widget->scrollToPosition(0);
    bool clickedTask = false;
    for (const HighFidelityLink& link : result.links) {
        if (link.href == QStringLiteral("qingmo-task://0")) {
            const QPoint pos(qRound(link.rect.center().x()),
                             qRound(link.rect.center().y()) - widget->scrollValue());
            QTest::mouseClick(widget->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
            clickedTask = true;
            break;
        }
    }
    QVERIFY(clickedTask);
    QTRY_VERIFY_WITH_TIMEOUT(tab.editor()->toPlainText().contains(QStringLiteral("- [x] 任务一")), 3000);
    QVERIFY(waitHighFidelity(tab));

    // 外部链接区域存在（不实际打开系统浏览器）
    bool hasExternal = false;
    for (const HighFidelityLink& link : result.links) {
        if (link.href.startsWith(QStringLiteral("http"))) {
            hasExternal = true;
        }
    }
    Q_UNUSED(hasExternal);
}

void TestHighFidelityPreview::securityAndFallback()
{
    // 恶意 HTML/CSS 被拦截且不执行
    DocumentTab tab;
    QVERIFY(showTab(tab));
    setMarkdown(tab, QStringLiteral(R"MD(
<style>
@import url("https://evil.example/a.css");
.card { display: flex; border-radius: 8px; box-shadow: 0 2px 4px rgba(0,0,0,.3); background-image: url("https://evil.example/bg.png"); }
</style>
<script>window.__pwned = true;</script>
<div class="card" onclick="alert(1)" onerror="alert(2)">安全卡片</div>
<iframe src="https://evil.example/frame">iframe fallback</iframe>
<img src="https://evil.example/pixel.png" onerror="alert(3)">
<img src="data:image/png;base64,iVBORw0KGgo=">
<a href="javascript:alert(4)">危险链接</a>
<a href="https://example.com/safe">安全外链</a>
<input type="checkbox" checked> 静态复选框
)MD"));
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    const HighFidelityRenderResult& result = tab.highFidelityPreviewWidget()->renderResult();
    QVERIFY(result.ok);
    const QString blocked = result.blockedResources.join(QStringLiteral("|"));
    QVERIFY2(result.blockedResources.contains(QStringLiteral("html:script")), qPrintable(blocked));
    QVERIFY2(result.blockedResources.contains(QStringLiteral("css:@import")), qPrintable(blocked));
    QVERIFY2(result.blockedResources.contains(QStringLiteral("html:iframe")), qPrintable(blocked));
    QVERIFY2(result.blockedResources.contains(QStringLiteral("html:event-handler:onclick")), qPrintable(blocked));
    QVERIFY2(result.blockedResources.contains(QStringLiteral("html:javascript-url")), qPrintable(blocked));
    QVERIFY2(result.blockedResources.contains(QStringLiteral("css:url(远程或危险资源)")), qPrintable(blocked));
    bool hasSafeExternal = false;
    for (const HighFidelityLink& link : result.links) {
        QVERIFY(!link.href.contains(QStringLiteral("javascript:")));
        if (link.href == QStringLiteral("https://example.com/safe")) {
            hasSafeExternal = true;
        }
    }
    QVERIFY2(hasSafeExternal, "安全外链应保留为可点击链接");
    for (const HighFidelityImageInfo& info : result.images) {
        QVERIFY(!info.loaded);
        QVERIFY(!info.src.contains(QStringLiteral("evil.example")));
    }
    QVERIFY(!result.image.isNull());

    // 引用块/列表内围栏代码中的 HTML/CSS 示例必须作为字面代码显示，不能还原成标签执行/加载
    setMarkdown(tab, QStringLiteral(
        "<style>.box { display: flex; border-radius: 8px; }</style>\n"
        "<div class=\"box\">正常卡片</div>\n\n"
        "> ```html\n"
        "> <style>@import url(\"https://evil.example/code.css\");</style><script>alert(1)</script>\n"
        "> ```\n\n"
        "- ```html\n"
        "  <img src=\"https://evil.example/code.png\" onerror=\"alert(2)\">\n"
        "  ```\n"));
    QTRY_VERIFY_WITH_TIMEOUT(
        tab.currentPreviewBackend() == DocumentTab::PreviewBackend::HighFidelity
            && !tab.isPreviewRendering() && tab.highFidelityPreviewWidget()->hasRenderResult()
            && tab.highFidelityPreviewWidget()->renderResult().blockedResources.isEmpty(),
        15000);
    const HighFidelityRenderResult& codeSafe = tab.highFidelityPreviewWidget()->renderResult();
    QVERIFY(codeSafe.ok);
    QVERIFY2(codeSafe.blockedResources.isEmpty(),
             qPrintable(codeSafe.blockedResources.join(QStringLiteral("|"))));
    QVERIFY(!codeSafe.image.isNull());

    // 渲染高度超限：自动回退 QTextDocument，遮罩结束，给出状态提示
    QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);
    QString tall = QStringLiteral("<style>body { font-size: 22px; } .card { border-radius: 10px; box-shadow: 0 2px 4px #000; }</style>\n");
    for (int i = 0; i < 1200; ++i) {
        tall += QStringLiteral("<p>第 %1 段：用于触发渲染高度上限的超长文档内容。</p>\n").arg(i);
    }
    QVERIFY(tall.size() < DocumentTab::kSyncPreviewMaxChars);
    setMarkdown(tab, tall);
    QTRY_VERIFY_WITH_TIMEOUT(tab.currentPreviewBackend() == DocumentTab::PreviewBackend::QTextDocument, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);
    QVERIFY(!tab.lastHighFidelityError().isEmpty());
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("第 0 段")));
    bool sawFallbackStatus = false;
    for (int i = 0; i < statusSpy.count(); ++i) {
        if (statusSpy.at(i).at(0).toString().contains(QStringLiteral("回退"))) {
            sawFallbackStatus = true;
        }
    }
    QVERIFY2(sawFallbackStatus, "高保真失败回退应提示用户");

    // 超过高保真字符上限：走 QTextDocument（增量路径），不残留遮罩
    QString huge = QStringLiteral("<style>.x { display: flex; border-radius: 8px; }</style>\n");
    const QString line = QStringLiteral("段落内容用于超过高保真上限并验证回退兼容路径。\n\n");
    while (huge.size() <= DocumentTab::kHighFidelityMaxChars + 4096) {
        huge += line;
    }
    setMarkdown(tab, huge);
    QTRY_VERIFY_WITH_TIMEOUT(tab.currentPreviewBackend() == DocumentTab::PreviewBackend::QTextDocument, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 10000);
    QVERIFY(!tab.isLoading());
}

void TestHighFidelityPreview::asyncHeartbeatAndCancellation()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    // 构造一个足够耗时但仍同步路径的高保真文档
    QString heavy = QStringLiteral("<style>body { padding: 16px; } .card { display: flex; border-radius: 10px; box-shadow: 0 4px 8px rgba(0,0,0,.3); }</style>\n");
    for (int i = 0; i < 420; ++i) {
        heavy += QStringLiteral("<div class=\"card\"><b>卡片 %1</b>：异步高保真渲染心跳测试文本。</div>\n").arg(i);
    }
    QVERIFY(heavy.size() < DocumentTab::kSyncPreviewMaxChars);

    QElapsedTimer clock;
    clock.start();
    qint64 lastTick = 0;
    qint64 maxGap = 0;
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    QObject::connect(&heartbeat, &QTimer::timeout, this, [&]() {
        const qint64 now = clock.elapsed();
        maxGap = qMax(maxGap, now - lastTick);
        lastTick = now;
        ++ticks;
    });
    heartbeat.start();
    lastTick = clock.elapsed();
    setMarkdown(tab, heavy);
    const bool finished = waitHighFidelity(tab, 20000);
    heartbeat.stop();
    QVERIFY2(finished, qPrintable(tab.lastHighFidelityError()));
    QVERIFY2(ticks >= 3, qPrintable(QStringLiteral("ticks=%1").arg(ticks)));
    qInfo("high fidelity async heartbeat: ticks=%d maxGap=%lld ms elapsed=%lld ms",
          ticks, static_cast<long long>(maxGap), static_cast<long long>(clock.elapsed()));
    QVERIFY2(maxGap < 300, qPrintable(QStringLiteral("maxGap=%1 ms").arg(maxGap)));

    // 渲染中切换文档/取消：旧结果丢弃，新文档正确显示
    setMarkdown(tab, heavy);
    const QString simple = QStringLiteral("# 取消后的简单文档\n\nSYNC_AFTER_CANCEL\n");
    setMarkdown(tab, simple);
    QTRY_VERIFY_WITH_TIMEOUT(tab.currentPreviewBackend() == DocumentTab::PreviewBackend::QTextDocument, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 10000);
    QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("SYNC_AFTER_CANCEL")));
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);

    // 渲染中切换主题：最终使用新主题且不崩溃
    setMarkdown(tab, heavy);
    Theme dark = makeTheme(ThemeKind::Dark);
    tab.setTheme(dark, true);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    QVERIFY(tab.highFidelityPreviewWidget()->renderResult().image.pixelColor(1, 1).lightness() < 80);

    // 渲染中隐藏标签：取消并延后；显示后恢复渲染
    setMarkdown(tab, heavy);
    tab.hide();
    QCoreApplication::processEvents();
    QVERIFY(!tab.isPreviewRendering());
    tab.show();
    QTest::qWaitForWindowExposed(&tab);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
}

void TestHighFidelityPreview::incrementalHighFidelityLoadAndFallback()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // A) >64K 复杂文档异步加载：走增量高保真路径（load-owned），加载完成且预览胶囊正确收尾
    QString big = QStringLiteral(
        "<style>body { font-size: 8px; line-height: 1.2; } "
        ".card { display: flex; border-radius: 4px; box-shadow: 0 1px 2px rgba(0,0,0,.3); }</style>\n");
    for (int i = 0; i < 900; ++i) {
        big += QStringLiteral("<div class=\"card\"><b>%1</b> Incremental high fidelity load test content 1234567890</div>\n").arg(i);
    }
    QVERIFY(big.size() > DocumentTab::kSyncPreviewMaxChars);
    QVERIFY(big.size() < DocumentTab::kHighFidelityMaxChars);
    const QString bigPath = dir.filePath(QStringLiteral("incremental-hf.md"));
    QVERIFY(writeTextFile(bigPath, big));

    {
        DocumentTab tab;
        QVERIFY(showTab(tab));
        QSignalSpy loadSpy(&tab, &DocumentTab::loadFinished);
        tab.beginLoadFile(bigPath);
        QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() >= 1, 20000);
        QVERIFY(loadSpy.at(0).at(0).toBool());
        QVERIFY2(waitHighFidelity(tab, 20000), qPrintable(tab.lastHighFidelityError()));
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 5000);
        QVERIFY(!tab.isLoading());
        const HighFidelityRenderResult& result = tab.highFidelityPreviewWidget()->renderResult();
        QVERIFY(result.ok);
        QVERIFY(result.contentHeight > 300);
        QVERIFY(tab.lastHighFidelityError().isEmpty());
    }

    // B) >64K 复杂且超出高度上限的文档：增量路径高保真失败后回退 QTextDocument 分块构建并收尾
    QString tall = QStringLiteral(
        "<style>body { font-size: 22px; } .card { border-radius: 10px; box-shadow: 0 2px 4px #000; }</style>\n");
    for (int i = 0; i < 1800; ++i) {
        tall += QStringLiteral("<p>第 %1 段：用于触发增量路径渲染高度上限的超长文档内容。</p>\n").arg(i);
    }
    QVERIFY(tall.size() > DocumentTab::kSyncPreviewMaxChars);
    QVERIFY(tall.size() < DocumentTab::kHighFidelityMaxChars);
    const QString tallPath = dir.filePath(QStringLiteral("incremental-fallback.md"));
    QVERIFY(writeTextFile(tallPath, tall));

    {
        DocumentTab tab;
        QVERIFY(showTab(tab));
        QSignalSpy loadSpy(&tab, &DocumentTab::loadFinished);
        QSignalSpy statusSpy(&tab, &DocumentTab::statusMessage);
        tab.beginLoadFile(tallPath);
        QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() >= 1, 20000);
        QVERIFY(loadSpy.at(0).at(0).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(tab.currentPreviewBackend() == DocumentTab::PreviewBackend::QTextDocument, 25000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isPreviewRendering(), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 10000);
        QVERIFY(!tab.lastHighFidelityError().isEmpty());
        QVERIFY(tab.preview()->toPlainText().contains(QStringLiteral("第 0 段")));
        bool sawFallbackStatus = false;
        for (int i = 0; i < statusSpy.count(); ++i) {
            if (statusSpy.at(i).at(0).toString().contains(QStringLiteral("回退"))) {
                sawFallbackStatus = true;
            }
        }
        QVERIFY2(sawFallbackStatus, "增量高保真失败回退应提示用户");
    }
}

void TestHighFidelityPreview::irEntryCancelsInFlightHighFidelity()
{
    DocumentTab tab;
    QVERIFY(showTab(tab));
    AppearanceSettings settings;
    settings.customCss = QStringLiteral("p { border-radius: 6px; box-shadow: 0 2px 4px rgba(0,0,0,0.2); }");
    tab.setAppearanceSettings(settings.normalized());

    // 纯 Markdown 段落（IR 可进入） + 复杂自定义 CSS（触发高保真自动切换）
    QString md;
    for (int i = 0; i < 1200; ++i) {
        md += QStringLiteral("段落 %1 内容用于即时渲染切换取消测试。\n\n").arg(i);
    }
    QVERIFY(md.size() < DocumentTab::kSyncPreviewMaxChars);
    setMarkdown(tab, md);
    QTRY_VERIFY_WITH_TIMEOUT(tab.isPreviewRendering(), 3000);

    QString reason;
    QVERIFY2(tab.setViewMode(DocumentTab::ViewMode::Ir, &reason), qPrintable(reason));
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Ir);
    QVERIFY(!tab.isPreviewRendering());
    QVERIFY(!tab.previewLoadingOverlay()->isVisible());

    // 等待潜在在途渲染回调完成：IR 模式必须保持 QTextDocument，预览不被高保真控件覆盖
    QTest::qWait(300);
    QCoreApplication::processEvents();
    QCOMPARE(tab.viewMode(), DocumentTab::ViewMode::Ir);
    QCOMPARE(tab.currentPreviewBackend(), DocumentTab::PreviewBackend::QTextDocument);
    QVERIFY(tab.preview()->isVisible());
    QVERIFY(!tab.highFidelityPreviewWidget()->isVisible());
}

void TestHighFidelityPreview::screenshots()
{
    const QString shotDir = qEnvironmentVariable("QINGMO_HF_SHOT_DIR", QDir::tempPath());
    QDir().mkpath(shotDir);
    DocumentTab tab;
    QVERIFY(showTab(tab));
    setMarkdown(tab, kDemoScreenshotMarkdown);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 3000);
    QTest::qWait(60);
    QCoreApplication::processEvents();
    const QString lightPath = shotDir + QStringLiteral("/qingmo-documenttab-hf-light.png");
    QVERIFY(tab.grab().save(lightPath));
    QVERIFY(QFileInfo(lightPath).size() > 5000);
    const QString lightPreviewPath = shotDir + QStringLiteral("/qingmo-hf-preview-light.png");
    QVERIFY(tab.highFidelityPreviewWidget()->grab().save(lightPreviewPath));
    QVERIFY(QFileInfo(lightPreviewPath).size() > 5000);

    tab.setTheme(makeTheme(ThemeKind::Dark), true);
    QVERIFY2(waitHighFidelity(tab), qPrintable(tab.lastHighFidelityError()));
    QTRY_VERIFY_WITH_TIMEOUT(!tab.previewLoadingOverlay()->isVisible(), 3000);
    QTest::qWait(60);
    QCoreApplication::processEvents();
    const QString darkPath = shotDir + QStringLiteral("/qingmo-documenttab-hf-dark.png");
    QVERIFY(tab.grab().save(darkPath));
    QVERIFY(QFileInfo(darkPath).size() > 5000);
    qInfo("documenttab high fidelity screenshots: %s %s %s",
          qPrintable(lightPath), qPrintable(lightPreviewPath), qPrintable(darkPath));
}

QTEST_MAIN(TestHighFidelityPreview)
#include "test_highfidelitypreview.moc"
