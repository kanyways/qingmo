// QingMo - 高保真 HTML/CSS 渲染组件测试（QtTest + offscreen）
#include <QtTest>

#include "rendering/highfidelityhtmlrenderer.h"

#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include <cmath>
#include <functional>

using qingmo::HighFidelityHtmlRenderer;
using qingmo::HighFidelityRenderOptions;
using qingmo::HighFidelityRenderResult;

namespace {

bool colorNear(const QColor& a, const QColor& b, int tolerance = 28)
{
    return std::abs(a.red() - b.red()) <= tolerance
        && std::abs(a.green() - b.green()) <= tolerance
        && std::abs(a.blue() - b.blue()) <= tolerance;
}

QRect boundingBoxOf(const QImage& image, const std::function<bool(const QColor&)>& pred,
                    const QRect& search = QRect())
{
    const QRect area = search.isNull()
        ? QRect(0, 0, image.width(), image.height())
        : search.intersected(QRect(0, 0, image.width(), image.height()));
    int minX = area.right() + 1;
    int minY = area.bottom() + 1;
    int maxX = -1;
    int maxY = -1;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            if (pred(image.pixelColor(x, y))) {
                minX = qMin(minX, x);
                maxX = qMax(maxX, x);
                minY = qMin(minY, y);
                maxY = qMax(maxY, y);
            }
        }
    }
    if (maxX < minX || maxY < minY) {
        return QRect();
    }
    return QRect(QPoint(minX, minY), QPoint(maxX, maxY));
}

int countMatching(const QImage& image, const std::function<bool(const QColor&)>& pred,
                  const QRect& search = QRect())
{
    const QRect area = search.isNull()
        ? QRect(0, 0, image.width(), image.height())
        : search.intersected(QRect(0, 0, image.width(), image.height()));
    int count = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            if (pred(image.pixelColor(x, y))) {
                ++count;
            }
        }
    }
    return count;
}

int minLuminance(const QImage& image, const QRect& area)
{
    int minLum = 255 * 3;
    const QRect r = area.intersected(QRect(0, 0, image.width(), image.height()));
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            const QColor c = image.pixelColor(x, y);
            minLum = qMin(minLum, c.red() + c.green() + c.blue());
        }
    }
    return minLum;
}

QColor centerColor(const QImage& image, const QRect& rect)
{
    const QPoint p = rect.center();
    if (!image.rect().contains(p)) {
        return QColor();
    }
    return image.pixelColor(p);
}

HighFidelityRenderOptions baseOptions(int width = 600)
{
    HighFidelityRenderOptions o;
    o.width = width;
    o.scale = 1.0;
    o.background = QColor(QStringLiteral("#ffffff"));
    return o;
}

} // namespace

class TestHighFidelityRenderer : public QObject
{
    Q_OBJECT

private slots:
    void basicMarkdownHtml();
    void flexRowAndColumn();
    void borderRadiusAndBoxShadow();
    void linearGradient();
    void cssVariables();
    void positionAndZIndex();
    void letterSpacing();
    void mediaQueries();
    void chineseTextRendering();
    void localImagesAndRejections();
    void scriptAndDangerousHtmlNeutralized();
    void extraCssInjection();
    void authorCssOverridesDefault();
    void emptyAndErrorInputs();
    void largeInputPerformance();
    void demoScreenshots();
};

void TestHighFidelityRenderer::basicMarkdownHtml()
{
    HighFidelityRenderOptions opt = baseOptions(700);
    const QString html = QStringLiteral(R"HTML(
        <h1>QingMo 高保真标题</h1>
        <p>正文 <strong>加粗</strong> 与 <a href="https://example.com/page" title="示例链接">链接</a></p>
        <ul><li>项目一</li><li>项目二</li></ul>
        <blockquote>引用段落</blockquote>
        <pre><code>int main() { return 0; }</code></pre>
        <table><tr><th>列A</th><th>列B</th></tr><tr><td>1</td><td>2</td></tr></table>
        <p><a href="#section">锚点链接</a></p>
        <h2 id="section">章节标题</h2>
    )HTML");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(!result.image.isNull());
    QCOMPARE(result.image.width(), 700);
    QVERIFY(result.contentHeight > 120);
    QCOMPARE(result.image.height(), result.contentHeight);
    QVERIFY(colorNear(result.image.pixelColor(0, 0), QColor(QStringLiteral("#ffffff")), 2));

    const int nonBg = countMatching(result.image, [](const QColor& c) {
        return c.red() < 240 || c.green() < 240 || c.blue() < 240;
    });
    QVERIFY2(nonBg > 1500, qPrintable(QStringLiteral("non-background pixels=%1").arg(nonBg)));

    QVERIFY2(result.links.size() >= 2, qPrintable(QString::number(result.links.size())));
    bool foundExternal = false;
    bool foundAnchor = false;
    for (const auto& link : result.links) {
        if (link.href == QLatin1String("https://example.com/page")) {
            foundExternal = true;
            QCOMPARE(link.title, QStringLiteral("示例链接"));
        }
        if (link.href == QLatin1String("#section")) {
            foundAnchor = true;
        }
        QVERIFY2(link.rect.width() > 0 && link.rect.height() > 0,
                 qPrintable(QStringLiteral("link rect empty for %1").arg(link.href)));
    }
    QVERIFY(foundExternal);
    QVERIFY(foundAnchor);
    bool foundSectionAnchor = false;
    for (const auto& anchor : result.anchors) {
        if (anchor.id == QLatin1String("section")) {
            foundSectionAnchor = anchor.rect.width() > 0 && anchor.rect.height() > 0;
        }
    }
    QVERIFY(foundSectionAnchor);

    // 暗色主题背景与文字色
    HighFidelityRenderOptions darkOpt = opt;
    darkOpt.dark = true;
    darkOpt.background = QColor();
    const HighFidelityRenderResult dark = HighFidelityHtmlRenderer::renderHtml(
        QStringLiteral("<h1>暗色标题</h1><p>暗色正文 paragraph</p>"), darkOpt);
    QVERIFY2(dark.ok, qPrintable(dark.error));
    QVERIFY(colorNear(dark.image.pixelColor(0, 0), QColor(QStringLiteral("#0E1014")), 3));
    const int darkInk = countMatching(dark.image, [](const QColor& c) {
        return c.red() > 150 && c.green() > 150 && c.blue() > 150;
    });
    QVERIFY2(darkInk > 100, qPrintable(QString::number(darkInk)));
}

void TestHighFidelityRenderer::flexRowAndColumn()
{
    HighFidelityRenderOptions opt = baseOptions(420);
    const QString rowHtml = QStringLiteral(R"HTML(
        <style>
          .row { display: flex; flex-direction: row; gap: 0px; padding: 10px; }
          .cell { width: 80px; height: 40px; }
          .red { background-color: #ff0000; }
          .green { background-color: #00ff00; }
        </style>
        <div class="row"><div class="cell red"></div><div class="cell green"></div></div>
    )HTML");
    const HighFidelityRenderResult row = HighFidelityHtmlRenderer::renderHtml(rowHtml, opt);
    QVERIFY2(row.ok, qPrintable(row.error));
    const QRect redBox = boundingBoxOf(row.image, [](const QColor& c) { return c.red() > 200 && c.green() < 80 && c.blue() < 80; });
    const QRect greenBox = boundingBoxOf(row.image, [](const QColor& c) { return c.green() > 200 && c.red() < 80 && c.blue() < 80; });
    QVERIFY(!redBox.isNull());
    QVERIFY(!greenBox.isNull());
    QVERIFY2(greenBox.left() >= redBox.right() - 2,
             qPrintable(QStringLiteral("row red=%1,%2 green=%3,%4").arg(redBox.left()).arg(redBox.top()).arg(greenBox.left()).arg(greenBox.top())));
    QVERIFY(std::abs(redBox.top() - greenBox.top()) <= 3);

    const QString colHtml = QStringLiteral(R"HTML(
        <style>
          .col { display: flex; flex-direction: column; padding: 10px; }
          .cell { width: 80px; height: 40px; }
          .red { background-color: #ff0000; }
          .green { background-color: #00ff00; }
        </style>
        <div class="col"><div class="cell red"></div><div class="cell green"></div></div>
    )HTML");
    const HighFidelityRenderResult col = HighFidelityHtmlRenderer::renderHtml(colHtml, opt);
    QVERIFY2(col.ok, qPrintable(col.error));
    const QRect redCol = boundingBoxOf(col.image, [](const QColor& c) { return c.red() > 200 && c.green() < 80 && c.blue() < 80; });
    const QRect greenCol = boundingBoxOf(col.image, [](const QColor& c) { return c.green() > 200 && c.red() < 80 && c.blue() < 80; });
    QVERIFY(!redCol.isNull());
    QVERIFY(!greenCol.isNull());
    QVERIFY2(greenCol.top() >= redCol.bottom() - 2,
             qPrintable(QStringLiteral("col red.bottom=%1 green.top=%2").arg(redCol.bottom()).arg(greenCol.top())));
    QVERIFY(std::abs(redCol.left() - greenCol.left()) <= 3);
}

void TestHighFidelityRenderer::borderRadiusAndBoxShadow()
{
    HighFidelityRenderOptions opt = baseOptions(320);
    opt.background = QColor(QStringLiteral("#ffffff"));
    const QString html = QStringLiteral(R"HTML(
        <style>
          .box { width: 120px; height: 70px; margin: 24px; background-color: #2266cc; border-radius: 24px; }
          .shadowed { width: 120px; height: 60px; margin: 24px; background-color: #ffffff;
                      box-shadow: 0px 8px 12px rgba(0, 0, 0, 0.65); }
        </style>
        <div class="box"></div>
        <div class="shadowed"></div>
    )HTML");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));

    // 圆角盒子：中心为蓝色，左上角外接矩形处应为背景色（被圆角裁掉）。
    const QRect blueBox = boundingBoxOf(result.image, [](const QColor& c) { return c.blue() > 150 && c.red() < 100; });
    QVERIFY(!blueBox.isNull());
    QVERIFY(colorNear(result.image.pixelColor(blueBox.center()), QColor(QStringLiteral("#2266cc")), 16));
    const QColor corner = result.image.pixelColor(blueBox.left() + 1, blueBox.top() + 1);
    QVERIFY2(colorNear(corner, QColor(QStringLiteral("#ffffff")), 10),
             qPrintable(QStringLiteral("corner=%1").arg(corner.name())));

    // 阴影：第二个白色卡片下方模糊区域应明显暗于白色背景，远处保持白色。
    const QRect shadowBand(40, 110, 230, 180);
    const int minLum = minLuminance(result.image, shadowBand);
    QVERIFY2(minLum < 700, qPrintable(QStringLiteral("shadow min luminance=%1").arg(minLum)));
    QVERIFY(colorNear(result.image.pixelColor(300, 20), QColor(QStringLiteral("#ffffff")), 4));
}

void TestHighFidelityRenderer::linearGradient()
{
    HighFidelityRenderOptions opt = baseOptions(300);
    const QString html = QStringLiteral(R"HTML(
        <style>
          .grad { width: 220px; height: 60px; margin: 12px;
                  background-image: linear-gradient(to right, #ff0000, #0000ff); }
        </style>
        <div class="grad"></div>
    )HTML");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    const QColor left = result.image.pixelColor(24, 42);
    const QColor right = result.image.pixelColor(220, 42);
    QVERIFY2(left.red() > left.blue() + 120,
             qPrintable(QStringLiteral("left=%1").arg(left.name())));
    QVERIFY2(right.blue() > right.red() + 120,
             qPrintable(QStringLiteral("right=%1").arg(right.name())));
    const QColor mid = result.image.pixelColor(122, 42);
    QVERIFY(mid.red() > 60 && mid.blue() > 60);
}

void TestHighFidelityRenderer::cssVariables()
{
    HighFidelityRenderOptions opt = baseOptions(300);
    const QString html = QStringLiteral(R"HTML(
        <style>
          :root { --brand: #ff8800; --pad: 10px; }
          .v { width: 120px; height: 40px; margin: var(--pad);
               background-color: var(--brand); border-radius: 6px; }
        </style>
        <div class="v"></div>
    )HTML");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    const QColor c = result.image.pixelColor(80, 40);
    QVERIFY2(colorNear(c, QColor(QStringLiteral("#ff8800")), 18),
             qPrintable(QStringLiteral("var color=%1").arg(c.name())));
}

void TestHighFidelityRenderer::positionAndZIndex()
{
    HighFidelityRenderOptions opt = baseOptions(320);
    const QString html = QStringLiteral(R"HTML(
        <style>
          .stage { position: relative; width: 220px; height: 120px; margin: 10px; }
          .a { position: absolute; left: 20px; top: 20px; width: 90px; height: 70px;
               background-color: #ff0000; z-index: 1; }
          .b { position: absolute; left: 70px; top: 45px; width: 90px; height: 70px;
               background-color: #00ff00; z-index: 5; }
        </style>
        <div class="stage"><div class="a"></div><div class="b"></div></div>
    )HTML");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    // stage 起点约 (10,10)。a 区域 (30..120, 30..100)，b 区域 (80..170, 55..125)
    const QColor onlyA = result.image.pixelColor(45, 45);
    const QColor overlap = result.image.pixelColor(100, 70);
    const QColor onlyB = result.image.pixelColor(155, 105);
    QVERIFY2(colorNear(onlyA, QColor(QStringLiteral("#ff0000")), 15), qPrintable(onlyA.name()));
    QVERIFY2(colorNear(onlyB, QColor(QStringLiteral("#00ff00")), 15), qPrintable(onlyB.name()));
    QVERIFY2(colorNear(overlap, QColor(QStringLiteral("#00ff00")), 15),
             qPrintable(QStringLiteral("overlap=%1（z-index 未生效）").arg(overlap.name())));
}

void TestHighFidelityRenderer::letterSpacing()
{
    HighFidelityRenderOptions opt = baseOptions(400);
    auto measureWidth = [&](int spacingPx) -> QRect {
        const QString html = QStringLiteral(
            "<style>.t { font-family: \"DejaVu Sans\", sans-serif; font-size: 32px; "
            "letter-spacing: %1px; color: #000000; margin: 0; }</style>"
            "<p class=\"t\">iiiiiiii</p>").arg(spacingPx);
        const HighFidelityRenderResult r = HighFidelityHtmlRenderer::renderHtml(html, opt);
        if (!r.ok) {
            qWarning("render failed: %s", qPrintable(r.error));
            return QRect();
        }
        return boundingBoxOf(r.image, [](const QColor& c) {
            return c.red() < 90 && c.green() < 90 && c.blue() < 90;
        });
    };
    const QRect normal = measureWidth(0);
    const QRect spaced = measureWidth(8);
    QVERIFY(!normal.isNull());
    QVERIFY(!spaced.isNull());
    QVERIFY2(spaced.width() >= normal.width() + 40,
             qPrintable(QStringLiteral("normal=%1 spaced=%2").arg(normal.width()).arg(spaced.width())));
}

void TestHighFidelityRenderer::mediaQueries()
{
    const QString html = QStringLiteral(R"HTML(
        <style>
          @media (min-width: 500px) { .m { background-color: #00aa00; } }
          @media (max-width: 350px) { .m { background-color: #aa0000; } }
        </style>
        <div class="m" style="width: 100px; height: 50px; margin: 10px;">media</div>
    )HTML");
    HighFidelityRenderOptions wide = baseOptions(600);
    const HighFidelityRenderResult rWide = HighFidelityHtmlRenderer::renderHtml(html, wide);
    QVERIFY2(rWide.ok, qPrintable(rWide.error));
    QVERIFY2(colorNear(rWide.image.pixelColor(60, 35), QColor(QStringLiteral("#00aa00")), 18),
             qPrintable(rWide.image.pixelColor(60, 35).name()));

    HighFidelityRenderOptions narrow = baseOptions(300);
    const HighFidelityRenderResult rNarrow = HighFidelityHtmlRenderer::renderHtml(html, narrow);
    QVERIFY2(rNarrow.ok, qPrintable(rNarrow.error));
    QVERIFY2(colorNear(rNarrow.image.pixelColor(60, 35), QColor(QStringLiteral("#aa0000")), 18),
             qPrintable(rNarrow.image.pixelColor(60, 35).name()));
}

void TestHighFidelityRenderer::chineseTextRendering()
{
    HighFidelityRenderOptions opt = baseOptions(240);
    const QString html = QStringLiteral(
        "<h1 style=\"font-size:20px;margin:0 0 8px 0\">中文标题测试</h1>"
        "<p style=\"font-size:16px;line-height:1.7;margin:0\">"
        "青墨是一款轻量级跨平台Markdown编辑器，支持中文排版、复杂CSS样式与高保真静态渲染，"
        "本段文字故意不包含空格以验证中文自动换行能力，同时检查字体回退是否能够正常绘制汉字与标点。"
        "</p>");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    const int ink = countMatching(result.image, [](const QColor& c) {
        return c.red() < 160 && c.green() < 160 && c.blue() < 160;
    });
    QVERIFY2(ink > 800, qPrintable(QStringLiteral("Chinese ink pixels=%1").arg(ink)));
    // 无空格中文长段必须换行：高度应明显超过单行标题 + 单行正文。
    QVERIFY2(result.contentHeight > 90, qPrintable(QStringLiteral("height=%1").arg(result.contentHeight)));
}

void TestHighFidelityRenderer::localImagesAndRejections()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString root = tempDir.path();
    QDir(root).mkpath(QStringLiteral("doc"));
    const QString docDir = root + QStringLiteral("/doc");

    QImage localImage(40, 30, QImage::Format_ARGB32);
    localImage.fill(QColor(QStringLiteral("#00aaff")));
    QVERIFY(localImage.save(docDir + QStringLiteral("/img.png")));

    QImage secretImage(30, 30, QImage::Format_ARGB32);
    secretImage.fill(QColor(QStringLiteral("#ff0000")));
    QVERIFY(secretImage.save(root + QStringLiteral("/secret.png")));

    QFile svgFile(docDir + QStringLiteral("/vector.svg"));
    QVERIFY(svgFile.open(QIODevice::WriteOnly));
    svgFile.write("<svg xmlns=\"http://www.w3.org/2000/svg\"><rect width=\"10\" height=\"10\" fill=\"red\"/></svg>");
    svgFile.close();

    HighFidelityRenderOptions opt = baseOptions(520);
    opt.baseDir = docDir;
    const QString html = QStringLiteral(R"HTML(
        <img src="img.png" width="40" height="30">
        <img src="../secret.png">
        <img src="/etc/passwd">
        <img src="https://example.com/remote.png">
        <img src="data:image/png;base64,iVBORw0KGgo=">
        <img src="vector.svg">
        <div style="width: 40px; height: 20px; background-image: url('img.png');"></div>
    )HTML");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.loadedImageCount, 1);
    const int bluePixels = countMatching(result.image, [](const QColor& c) {
        return c.blue() > 200 && c.green() > 120 && c.red() < 80;
    });
    QVERIFY2(bluePixels >= 40 * 30, qPrintable(QStringLiteral("blue pixels=%1").arg(bluePixels)));
    const int redPixels = countMatching(result.image, [](const QColor& c) {
        return c.red() > 200 && c.green() < 80 && c.blue() < 80;
    });
    QCOMPARE(redPixels, 0);
    bool hasImageBlocked = false;
    for (const QString& item : result.blockedResources) {
        if (item.startsWith(QLatin1String("image:")) || item.startsWith(QLatin1String("html:remote"))) {
            hasImageBlocked = true;
        }
    }
    QVERIFY(hasImageBlocked);
}

void TestHighFidelityRenderer::scriptAndDangerousHtmlNeutralized()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    HighFidelityRenderOptions opt = baseOptions(520);
    opt.baseDir = tempDir.path();
    const QString html = QStringLiteral(R"HTML(
        <script>document.body.innerHTML = '<h1>PWNED</h1>';</script>
        <h1>安全标题</h1>
        <div onclick="alert(1)" onmouseover="alert(2)"
             style="background-color: rgb(0, 170, 0); width: 100px; height: 30px;">安全块</div>
        <a href="javascript:alert(3)">危险链接</a>
        <a href="https://example.com/doc">外部链接</a>
        <iframe src="https://evil.example/frame">iframe fallback</iframe>
        <object data="https://evil.example/obj"></object>
        <embed src="https://evil.example/embed">
        <link rel="stylesheet" href="https://evil.example/style.css">
        <style>
          @import url("https://evil.example/a.css");
          .safe { background-color: rgb(200, 0, 0); width: 50px; height: 20px; }
          .bg { background-image: url("https://evil.example/bg.png"); }
        </style>
        <div class="safe"></div>
        <div class="bg" style="width:20px;height:20px"></div>
        <img src="https://evil.example/pixel.png" onerror="alert(4)">
    )HTML");
    QStringList blocked;
    const QString safe = HighFidelityHtmlRenderer::sanitizeHtml(html, &blocked);
    QVERIFY(!safe.contains(QStringLiteral("<script"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("onclick"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("onerror"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("javascript:"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("<iframe"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("<object"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("<embed"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("@import"), Qt::CaseInsensitive));
    QVERIFY(!safe.contains(QStringLiteral("evil.example"), Qt::CaseInsensitive));
    QVERIFY(safe.contains(QStringLiteral("安全标题")));
    QVERIFY(safe.contains(QStringLiteral("安全块")));
    QVERIFY(blocked.contains(QStringLiteral("html:script")));
    QVERIFY(blocked.contains(QStringLiteral("html:event-handler:onclick")));
    QVERIFY(blocked.contains(QStringLiteral("html:javascript-url")));
    QVERIFY(blocked.contains(QStringLiteral("css:@import")));

    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    const int green = countMatching(result.image, [](const QColor& c) {
        return c.green() > 130 && c.red() < 60 && c.blue() < 60;
    });
    const int red = countMatching(result.image, [](const QColor& c) {
        return c.red() > 160 && c.green() < 50 && c.blue() < 50;
    });
    QVERIFY2(green > 1000, qPrintable(QStringLiteral("green=%1").arg(green)));
    QVERIFY2(red > 300, qPrintable(QStringLiteral("red=%1").arg(red)));
    QCOMPARE(result.links.size(), 1);
    QCOMPARE(result.links.first().href, QStringLiteral("https://example.com/doc"));
    QVERIFY(result.blockedResources.contains(QStringLiteral("html:iframe")));
    QVERIFY(result.blockedResources.contains(QStringLiteral("css:url(远程或危险资源)")));
}

void TestHighFidelityRenderer::extraCssInjection()
{
    HighFidelityRenderOptions opt = baseOptions(300);
    opt.extraCss = QStringLiteral(R"CSS(
        @import url("https://evil.example/x.css");
        .card { width: 140px; height: 60px; margin: 12px; background-color: #123456;
                border-radius: 10px; box-shadow: 0 2px 4px rgba(0,0,0,0.4); }
    )CSS");
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(
        QStringLiteral("<div class=\"card\">卡片</div>"), opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY2(colorNear(result.image.pixelColor(80, 42), QColor(QStringLiteral("#123456")), 12),
             qPrintable(result.image.pixelColor(80, 42).name()));
    QVERIFY(result.blockedResources.contains(QStringLiteral("css:@import")));
}

void TestHighFidelityRenderer::authorCssOverridesDefault()
{
    HighFidelityRenderOptions opt = baseOptions(400);
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(
        QStringLiteral(
            "<style>.hero { background-color: #000000; padding: 10px; } "
            ".hero h1 { color: #ffffff; margin: 0; }</style>"
            "<div class=\"hero\"><h1>XXXXXXXX</h1></div>"),
        opt);
    QVERIFY2(result.ok, qPrintable(result.error));
    // 文档作者样式 .hero h1 的优先级高于内置默认 h1，白色标题应绘制在黑色背景上
    const int white = countMatching(result.image, [](const QColor& c) {
        return c.red() > 220 && c.green() > 220 && c.blue() > 220;
    });
    QVERIFY2(white > 50, qPrintable(QStringLiteral("white=%1").arg(white)));
}

void TestHighFidelityRenderer::emptyAndErrorInputs()
{
    HighFidelityRenderOptions opt = baseOptions(400);
    const HighFidelityRenderResult empty = HighFidelityHtmlRenderer::renderHtml(QString(), opt);
    QVERIFY(!empty.ok);
    QVERIFY(!empty.error.isEmpty());
    QVERIFY(empty.image.isNull());

    const HighFidelityRenderResult spaces = HighFidelityHtmlRenderer::renderHtml(QStringLiteral("   \n\t "), opt);
    QVERIFY(!spaces.ok);
    QVERIFY(!spaces.error.isEmpty());

    HighFidelityRenderOptions badWidth = opt;
    badWidth.width = 0;
    const HighFidelityRenderResult rBadWidth = HighFidelityHtmlRenderer::renderHtml(QStringLiteral("<p>x</p>"), badWidth);
    QVERIFY(!rBadWidth.ok);
    QVERIFY(!rBadWidth.error.isEmpty());

    HighFidelityRenderOptions badScale = opt;
    badScale.scale = 0.0;
    const HighFidelityRenderResult rBadScale = HighFidelityHtmlRenderer::renderHtml(QStringLiteral("<p>x</p>"), badScale);
    QVERIFY(!rBadScale.ok);

    HighFidelityRenderOptions tinyLimit = opt;
    tinyLimit.maxHtmlChars = 8;
    const HighFidelityRenderResult rTooBig = HighFidelityHtmlRenderer::renderHtml(QStringLiteral("<p>1234567890</p>"), tinyLimit);
    QVERIFY(!rTooBig.ok);
    QVERIFY(!rTooBig.error.isEmpty());

    HighFidelityRenderOptions tinyHeight = opt;
    tinyHeight.maxHeight = 20;
    const HighFidelityRenderResult rTooHigh = HighFidelityHtmlRenderer::renderHtml(
        QStringLiteral("<p>第一段</p><p>第二段</p><p>第三段</p>"), tinyHeight);
    QVERIFY(!rTooHigh.ok);
    QVERIFY(!rTooHigh.error.isEmpty());

    // 畸形 HTML 应尽量容错渲染，不崩溃。
    const HighFidelityRenderResult malformed = HighFidelityHtmlRenderer::renderHtml(
        QStringLiteral("<div><p>未闭合<b>粗体<div>块</span>文本"), opt);
    QVERIFY2(malformed.ok, qPrintable(malformed.error));
    QVERIFY(!malformed.image.isNull());
}

void TestHighFidelityRenderer::largeInputPerformance()
{
    HighFidelityRenderOptions opt = baseOptions(700);
    const QString chunk = QStringLiteral(
        "<p>青墨高保真渲染性能测试文本 with some English words and numbers 1234567890.</p>\n");
    QString html;
    html.reserve(1024 * 1024 + chunk.size());
    while (html.size() < 1024 * 1024) {
        html += chunk;
    }
    QVERIFY(html.size() >= 1024 * 1024);
    QElapsedTimer timer;
    timer.start();
    const HighFidelityRenderResult result = HighFidelityHtmlRenderer::renderHtml(html, opt);
    const qint64 elapsed = timer.elapsed();
    qInfo("1MB HTML render elapsed=%lld ms, ok=%d, contentHeight=%d, error=%s",
          static_cast<long long>(elapsed), result.ok ? 1 : 0, result.contentHeight,
          qPrintable(result.error));
    QVERIFY2(elapsed < 20000, qPrintable(QStringLiteral("1MB render too slow: %1 ms").arg(elapsed)));
    if (result.ok) {
        QVERIFY(!result.image.isNull());
        QVERIFY(result.contentHeight <= opt.maxHeight);
    } else {
        QVERIFY(!result.error.isEmpty());
    }
}

void TestHighFidelityRenderer::demoScreenshots()
{
    const QString lightHtml = QStringLiteral(R"HTML(
      <div class="hero">
        <div class="hero-title">青墨高保真渲染</div>
        <div class="hero-sub">litehtml + QPainter · 离线 · 无脚本</div>
      </div>
      <div class="row">
        <div class="card c1"><div class="dot red"></div><div class="card-title">Flex 横向布局</div><div class="muted">圆角 · 边框 · 阴影</div></div>
        <div class="card c2"><div class="dot green"></div><div class="card-title">CSS 渐变背景</div><div class="muted">linear-gradient 从左到右</div></div>
        <div class="card c3"><div class="dot blue"></div><div class="card-title">中文排版</div><div class="muted">自动换行 · 字体回退</div></div>
      </div>
      <h2>代码与表格</h2>
      <pre><code>auto result = HighFidelityHtmlRenderer::renderHtml(html, options);</code></pre>
      <table>
        <tr><th>特性</th><th>状态</th></tr>
        <tr><td>flex 行/列</td><td>支持</td></tr>
        <tr><td>border-radius / box-shadow</td><td>支持</td></tr>
        <tr><td>linear-gradient / var()</td><td>支持</td></tr>
      </table>
      <p class="muted">链接示例：<a href="https://example.com">Example Link</a>，变量强调色 <span class="accent">var(--accent)</span>。</p>
    )HTML");
    const QString css = QStringLiteral(R"CSS(
      :root { --accent: #d9480f; }
      body { padding: 20px; }
      .hero { background-image: linear-gradient(120deg, #0b5fff, #6f42c1); color: #ffffff;
              padding: 22px; border-radius: 14px; box-shadow: 0 10px 18px rgba(8, 40, 120, 0.35); }
      .hero-title { font-size: 30px; font-weight: 700; }
      .hero-sub { font-size: 14px; margin-top: 6px; color: #e6edff; }
      .row { display: flex; flex-direction: row; margin: 18px 0 6px 0; }
      .card { flex: 1; margin-right: 12px; padding: 14px; border: 1px solid var(--qingmo-border);
              border-radius: 12px; background-color: var(--qingmo-surface); color: var(--qingmo-fg);
              box-shadow: 0 6px 12px rgba(0,0,0,0.16); }
      .card-title { font-weight: 600; margin: 6px 0 4px 0; color: var(--qingmo-heading); }
      .dot { width: 18px; height: 18px; border-radius: 9px; }
      .dot.red { background-color: #e03131; }
      .dot.green { background-color: #2f9e44; }
      .dot.blue { background-color: #1971c2; }
      .muted { color: var(--qingmo-muted); font-size: 13px; }
      .accent { color: var(--accent); font-weight: 600; }
      h2 { margin: 18px 0 8px 0; }
      pre { border-radius: 10px; }
      th, td { border-radius: 0; }
    )CSS");

    HighFidelityRenderOptions light = baseOptions(760);
    light.extraCss = css;
    const HighFidelityRenderResult rLight = HighFidelityHtmlRenderer::renderHtml(lightHtml, light);
    QVERIFY2(rLight.ok, qPrintable(rLight.error));
    const QString pathLight = QDir::tempPath() + QStringLiteral("/qingmo-highfidelity-demo-light.png");
    QVERIFY(rLight.image.save(pathLight));
    QVERIFY(QFileInfo(pathLight).size() > 1000);

    HighFidelityRenderOptions dark = light;
    dark.dark = true;
    dark.background = QColor();
    const HighFidelityRenderResult rDark = HighFidelityHtmlRenderer::renderHtml(lightHtml, dark);
    QVERIFY2(rDark.ok, qPrintable(rDark.error));
    const QString pathDark = QDir::tempPath() + QStringLiteral("/qingmo-highfidelity-demo-dark.png");
    QVERIFY(rDark.image.save(pathDark));
    QVERIFY(QFileInfo(pathDark).size() > 1000);

    // 第三张：纯 CSS 特性展示（flex 列 + 渐变 + 圆角阴影 + 中文）
    HighFidelityRenderOptions feat = baseOptions(560);
    feat.extraCss = QStringLiteral(R"CSS(
      body { padding: 18px; }
      .col { display: flex; flex-direction: column; }
      .banner { background-image: linear-gradient(to right, #12b886, #15aabf);
                border-radius: 16px; padding: 16px; color: #ffffff; }
      .banner h3 { color: #ffffff; margin: 0 0 4px 0; }
      .tile { margin-top: 12px; padding: 14px; border-radius: 12px; background-color: #ffffff;
              border: 1px solid #d0d7de; box-shadow: 0 8px 16px rgba(0, 0, 0, 0.22); }
      .pill { display: inline-block; padding: 2px 8px; border-radius: 10px; background-color: #e7f5ff; color: #1971c2; }
    )CSS");
    const QString featHtml = QStringLiteral(R"HTML(
      <div class="col">
        <div class="banner">
          <h3>CSS 特性验收示例</h3>
          <div>渐变标题栏 · border-radius · box-shadow · flex column</div>
        </div>
        <div class="tile"><span class="pill">青墨</span> 圆角阴影卡片中的中文与 English 混排</div>
        <div class="tile">第二张卡片：box-shadow 柔化边缘，白色背景与浅灰边框。</div>
      </div>
    )HTML");
    const HighFidelityRenderResult rFeat = HighFidelityHtmlRenderer::renderHtml(featHtml, feat);
    QVERIFY2(rFeat.ok, qPrintable(rFeat.error));
    const QString pathFeat = QDir::tempPath() + QStringLiteral("/qingmo-highfidelity-demo-features.png");
    QVERIFY(rFeat.image.save(pathFeat));
    QVERIFY(QFileInfo(pathFeat).size() > 1000);
    qInfo("screenshots saved: %s %s %s",
          qPrintable(pathLight), qPrintable(pathDark), qPrintable(pathFeat));
}

QTEST_MAIN(TestHighFidelityRenderer)
#include "test_highfidelityrenderer.moc"
