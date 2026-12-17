// QingMo - LaTeX 数学公式真排版渲染测试
#include "rendering/mathrenderer.h"

#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QtTest>

#include <cmath>

using namespace qingmo;

namespace {

const QString kShotDir = QStringLiteral("/tmp/math_shots");

/** 保存渲染截图为 PNG，供人工视觉复核。 */
void saveShot(const QString& name, const MathResult& res)
{
    if (!res.ok || res.image.isNull())
        return;
    QDir().mkpath(kShotDir);
    res.image.save(kShotDir + QLatin1Char('/') + name);
}

bool isGood(const MathResult& res, int minWidth = 1, int minHeight = 1)
{
    return res.ok && !res.image.isNull()
           && res.image.width() >= minWidth && res.image.height() >= minHeight;
}

/** 统计明显偏离背景色的像素数（透明背景时按 alpha 统计），用于确认非空白图像。 */
int nonBackgroundPixels(const QImage& img, const QColor& bg, int tolerance = 16)
{
    if (img.isNull())
        return 0;
    const bool transparentBg = bg.alpha() == 0;
    int count = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (transparentBg) {
                if (c.alpha() > tolerance)
                    ++count;
            } else if (qAbs(c.red() - bg.red()) > tolerance
                       || qAbs(c.green() - bg.green()) > tolerance
                       || qAbs(c.blue() - bg.blue()) > tolerance
                       || qAbs(c.alpha() - bg.alpha()) > tolerance) {
                ++count;
            }
        }
    }
    return count;
}

/** 统计接近指定颜色的像素数（用于前景色/背景色验证）。 */
int countPixelsNear(const QImage& img, const QColor& target, int tolerance = 24)
{
    if (img.isNull())
        return 0;
    int count = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (qAbs(c.red() - target.red()) <= tolerance
                && qAbs(c.green() - target.green()) <= tolerance
                && qAbs(c.blue() - target.blue()) <= tolerance
                && qAbs(c.alpha() - target.alpha()) <= tolerance) {
                ++count;
            }
        }
    }
    return count;
}

/** 统计 MicroTeX 未知命令降级时使用的红色告警像素，用于确认合法公式没有落入降级。 */
int errorRedPixels(const QImage& img)
{
    if (img.isNull())
        return 0;
    int count = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() > 128 && c.red() > 180 && c.green() < 80 && c.blue() < 80)
                ++count;
        }
    }
    return count;
}

MathStyle lightStyle(int fontSizePx = 24)
{
    MathStyle style;
    style.foreground = QColor(QStringLiteral("#1F2328"));
    style.background = QColor(Qt::white);
    style.fontSizePx = fontSizePx;
    return style;
}

void verifyValid(const MathResult& res, const char* what, int minWidth = 1, int minHeight = 1)
{
    QVERIFY2(res.ok, qPrintable(QStringLiteral("%1：%2").arg(QString::fromUtf8(what), res.error)));
    QVERIFY2(!res.image.isNull(),
             qPrintable(QStringLiteral("%1：image 不应为空").arg(QString::fromUtf8(what))));
    QVERIFY2(res.image.width() >= minWidth && res.image.height() >= minHeight,
             qPrintable(QStringLiteral("%1：尺寸 %2x%3 过小")
                            .arg(QString::fromUtf8(what))
                            .arg(res.image.width())
                            .arg(res.image.height())));
}

} // namespace

class TestMath : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void availableAndSupported();
    void inlineBasicAndDelimiters();
    void displayModeLayout();
    void fractionsRootsScripts();
    void greekOperatorsFunctions();
    void matrixCasesAligned();
    void textChineseAndFonts();
    void unicodeGreekMappedToBuiltin();
    void unknownCommandGraceful();
    void emptyAndInvalidStyle();
    void securityLimitsAndMacros();
    void styleColorFontSizeDpi();
    void maxWidthWrapping();
    void cacheConsistency();
    void performanceTiming();
};

void TestMath::initTestCase()
{
    QVERIFY2(qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr,
             "测试需要 QGuiApplication（由 QTEST_MAIN 创建）");
    QDir().mkpath(kShotDir);
    QDir dir(kShotDir);
    for (const QFileInfo& fi : dir.entryInfoList(QStringList() << QStringLiteral("*.png"), QDir::Files))
        QFile::remove(fi.absoluteFilePath());
    clearMathCache();
    QCOMPARE(mathCacheSize(), 0);
}

void TestMath::availableAndSupported()
{
    QVERIFY(mathRendererAvailable());
    const QStringList features = supportedMathConstructs();
    const QStringList required = {
        QStringLiteral("\\frac"), QStringLiteral("\\sqrt"), QStringLiteral("\\sum"),
        QStringLiteral("\\int"), QStringLiteral("\\begin{pmatrix}"),
        QStringLiteral("\\begin{cases}"), QStringLiteral("\\begin{aligned}"),
        QStringLiteral("\\text{}"), QStringLiteral("\\mathbb{}"),
        QStringLiteral("\\left...\\right")
    };
    for (const QString& item : required)
        QVERIFY2(features.contains(item), qPrintable(item));
}

void TestMath::inlineBasicAndDelimiters()
{
    const MathStyle style = lightStyle(24);
    const QString src = QStringLiteral("E = mc^2 + \\frac{a}{b} + \\sqrt{x^2 + y^2}");
    const MathResult res = renderMath(src, style, false);
    verifyValid(res, "inline basic", 120, 24);
    QVERIFY(nonBackgroundPixels(res.image, QColor(Qt::white)) > 400);
    QCOMPARE(errorRedPixels(res.image), 0);
    saveShot(QStringLiteral("01_inline_light.png"), res);

    // 外层 $...$ 与 HTML 实体转义应等价于原始公式
    const MathResult plain = renderMath(QStringLiteral("a < b"), style, false);
    const MathResult wrapped = renderMath(QStringLiteral("$a &lt; b$"), style, false);
    verifyValid(plain, "plain less-than", 20, 10);
    verifyValid(wrapped, "wrapped html-escaped", 20, 10);
    QVERIFY(plain.image == wrapped.image);
    QCOMPARE(errorRedPixels(plain.image), 0);
}

void TestMath::displayModeLayout()
{
    const MathStyle style = lightStyle(28);
    const QString src = QStringLiteral("\\sum_{i=1}^{n} i^2 = \\frac{n(n+1)(2n+1)}{6}");
    const MathResult inlineRes = renderMath(src, style, false);
    const MathResult displayRes = renderMath(src, style, true);
    verifyValid(inlineRes, "inline sum", 100, 24);
    verifyValid(displayRes, "display sum", 100, 24);
    QCOMPARE(errorRedPixels(inlineRes.image), 0);
    QCOMPARE(errorRedPixels(displayRes.image), 0);
    // 展示模式上下限位于求和号正上方/下方，高度应明显大于行内模式
    QVERIFY2(displayRes.image.height() > inlineRes.image.height() + 6,
             qPrintable(QStringLiteral("display h=%1 inline h=%2")
                            .arg(displayRes.image.height())
                            .arg(inlineRes.image.height())));
    saveShot(QStringLiteral("02_inline_sum.png"), inlineRes);
    saveShot(QStringLiteral("02_display_sum.png"), displayRes);

    const MathResult integral = renderMath(
        QStringLiteral("\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}"), style, true);
    verifyValid(integral, "display integral", 120, 30);
    QCOMPARE(errorRedPixels(integral.image), 0);
    saveShot(QStringLiteral("03_display_integral.png"), integral);
}

void TestMath::fractionsRootsScripts()
{
    const MathStyle style = lightStyle(24);
    const MathResult plain = renderMath(QStringLiteral("a+b"), style, false);
    verifyValid(plain, "plain a+b", 20, 10);

    const MathResult frac = renderMath(QStringLiteral("\\frac{a}{b}+\\dfrac{c}{d}+\\tfrac{e}{f}"), style, false);
    verifyValid(frac, "fractions", 50, 30);
    QCOMPARE(errorRedPixels(frac.image), 0);
    QVERIFY2(frac.image.height() > plain.image.height() + 6,
             qPrintable(QStringLiteral("frac h=%1 plain h=%2")
                            .arg(frac.image.height())
                            .arg(plain.image.height())));
    saveShot(QStringLiteral("04_fractions.png"), frac);

    const MathResult roots = renderMath(
        QStringLiteral("\\sqrt{x^2 + y^2} + \\sqrt[3]{\\frac{1}{x}} + x_i^{2^n} + x^{y}_{z}"),
        style, false);
    verifyValid(roots, "roots and scripts", 80, 30);
    QCOMPARE(errorRedPixels(roots.image), 0);
    saveShot(QStringLiteral("05_roots_scripts.png"), roots);
}

void TestMath::greekOperatorsFunctions()
{
    const MathStyle style = lightStyle(24);

    const MathResult greek = renderMath(
        QStringLiteral("\\alpha+\\beta+\\gamma+\\delta+\\theta+\\lambda+\\mu+\\pi+\\rho+\\sigma+\\phi+\\omega"),
        style, false);
    verifyValid(greek, "greek letters", 120, 16);
    QCOMPARE(errorRedPixels(greek.image), 0);

    const MathResult ops = renderMath(
        QStringLiteral("a\\times b\\cdot c\\div d\\pm e,\\ x\\le y\\ge z\\ne w\\approx v\\equiv u,\\ "
                       "x\\to y\\Rightarrow z,\\ a\\in A,\\ \\sum_{i=1}^n i,\\ \\prod_{j=1}^m j,\\ "
                       "\\int_0^\\infty f(x)\\,dx,\\ \\infty,\\ \\partial f,\\ \\nabla g,\\ \\ldots"),
        style, false);
    verifyValid(ops, "operators", 200, 30);
    QCOMPARE(errorRedPixels(ops.image), 0);

    const MathResult funcs = renderMath(
        QStringLiteral("\\sin x+\\cos x+\\log x+\\ln x+\\lim_{x\\to 0}\\frac{\\sin x}{x}+\\max(a,b)+\\min(a,b)"),
        style, false);
    verifyValid(funcs, "functions", 150, 30);
    QCOMPARE(errorRedPixels(funcs.image), 0);

    saveShot(QStringLiteral("06_greek.png"), greek);
    saveShot(QStringLiteral("07_operators.png"), ops);
    saveShot(QStringLiteral("08_functions.png"), funcs);
}

void TestMath::matrixCasesAligned()
{
    const MathStyle style = lightStyle(24);

    const MathResult matrix = renderMath(
        QStringLiteral("\\mathbf{A}=\\begin{bmatrix} a_{11} & a_{12} \\\\ a_{21} & a_{22} \\end{bmatrix},"
                       "\\quad \\begin{pmatrix} x & y \\\\ z & w \\end{pmatrix}"),
        style, true);
    verifyValid(matrix, "matrix", 120, 40);
    QCOMPARE(errorRedPixels(matrix.image), 0);
    QVERIFY2(matrix.image.height() >= style.fontSizePx * 2,
             qPrintable(QStringLiteral("matrix h=%1").arg(matrix.image.height())));
    saveShot(QStringLiteral("09_matrix.png"), matrix);

    const MathResult cases = renderMath(
        QStringLiteral("f(x)=\\begin{cases} x, & x\\ge 0 \\\\ -x, & x<0 \\end{cases}"), style, true);
    verifyValid(cases, "cases", 80, 40);
    QCOMPARE(errorRedPixels(cases.image), 0);
    saveShot(QStringLiteral("10_cases.png"), cases);

    const MathResult aligned = renderMath(
        QStringLiteral("\\begin{aligned} (a+b)^2 &= a^2+2ab+b^2 \\\\ (a-b)^2 &= a^2-2ab+b^2 \\end{aligned}"),
        style, true);
    verifyValid(aligned, "aligned", 90, 40);
    QCOMPARE(errorRedPixels(aligned.image), 0);
    QVERIFY2(aligned.image.height() >= style.fontSizePx * 2,
             qPrintable(QStringLiteral("aligned h=%1").arg(aligned.image.height())));
    saveShot(QStringLiteral("11_aligned.png"), aligned);
}

void TestMath::textChineseAndFonts()
{
    const MathStyle style = lightStyle(24);

    const MathResult plainMath = renderMath(QStringLiteral("\\pi r^2"), style, false);
    verifyValid(plainMath, "plain pi r^2", 20, 10);

    const MathResult cn = renderMath(
        QStringLiteral("\\text{面积} = \\pi r^2\\quad \\text{（中文混排）}"), style, false);
    verifyValid(cn, "chinese text", 120, 20);
    QCOMPARE(errorRedPixels(cn.image), 0);
    QVERIFY2(cn.image.width() > plainMath.image.width() + 40,
             qPrintable(QStringLiteral("text width=%1 math width=%2")
                            .arg(cn.image.width())
                            .arg(plainMath.image.width())));
    saveShot(QStringLiteral("12_text_chinese.png"), cn);

    const MathResult fonts = renderMath(
        QStringLiteral("\\mathbb{R},\\ \\mathrm{d}x,\\ \\mathbf{v},\\ \\mathit{f},\\ "
                       "\\mathsf{A},\\ \\mathtt{x},\\ \\text{Hi}"),
        style, false);
    verifyValid(fonts, "fonts", 120, 16);
    QCOMPARE(errorRedPixels(fonts.image), 0);
    saveShot(QStringLiteral("13_fonts.png"), fonts);

    // 自定义文本字体族应可配置且不影响渲染成功
    MathStyle customFont = style;
    customFont.fontFamily = QStringLiteral("DejaVu Serif");
    const MathResult custom = renderMath(QStringLiteral("\\text{面积}=1"), customFont, false);
    verifyValid(custom, "custom text font", 40, 16);
    saveShot(QStringLiteral("14_text_custom_font.png"), custom);
}

void TestMath::unicodeGreekMappedToBuiltin()
{
    // 原始 Unicode 希腊字母由封装层映射为内置 \alpha 等命令（不依赖已移除的 GPL 字体包）
    const MathStyle style = lightStyle(24);
    const MathResult mapped = renderMath(QStringLiteral("α + β = γ"), style, false);
    const MathResult commands = renderMath(QStringLiteral("\\alpha + \\beta = \\gamma"), style, false);
    verifyValid(mapped, "unicode greek mapped", 50, 14);
    verifyValid(commands, "greek commands", 50, 14);
    QCOMPARE(errorRedPixels(mapped.image), 0);
    QVERIFY(mapped.image == commands.image);
    saveShot(QStringLiteral("15_unicode_greek.png"), mapped);
}

void TestMath::unknownCommandGraceful()
{
    const MathStyle style = lightStyle(24);
    const MathResult unknown = renderMath(
        QStringLiteral("\\unknowncommand{x} + \\frac{1}{2}"), style, false);
    verifyValid(unknown, "unknown command", 60, 20);
    saveShot(QStringLiteral("16_unknown_command.png"), unknown);

    // 未知环境与畸形输入均不得崩溃或卡死
    QElapsedTimer timer;
    timer.start();
    const MathResult unknownEnv = renderMath(
        QStringLiteral("\\begin{unknownenv} a \\end{unknownenv}"), style, false);
    QVERIFY(timer.elapsed() < 2000);
    QVERIFY2(unknownEnv.ok ? !unknownEnv.image.isNull() : !unknownEnv.error.isEmpty(),
             "未知环境应有降级图像或中文错误");
    if (unknownEnv.ok && !unknownEnv.image.isNull())
        saveShot(QStringLiteral("17_unknown_environment.png"), unknownEnv);

    timer.restart();
    const MathResult malformed = renderMath(QStringLiteral("\\frac{1}{2"), style, false);
    QVERIFY(timer.elapsed() < 2000);
    QVERIFY2(malformed.ok ? !malformed.image.isNull() : !malformed.error.isEmpty(),
             "畸形输入应有降级图像或中文错误");
    if (malformed.ok)
        saveShot(QStringLiteral("18_malformed.png"), malformed);
}

void TestMath::emptyAndInvalidStyle()
{
    const MathStyle style = lightStyle(24);
    const QStringList empties = {
        QString(), QStringLiteral("   \n\t "), QStringLiteral("$$ $$"), QStringLiteral("$ $")
    };
    for (const QString& e : empties) {
        const MathResult res = renderMath(e, style, false);
        QVERIFY(!res.ok);
        QVERIFY(res.image.isNull());
        QVERIFY(res.error.contains(QStringLiteral("空")));
    }

    MathStyle badFont = style;
    badFont.fontSizePx = 0;
    MathResult res = renderMath(QStringLiteral("x"), badFont, false);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("字号")));

    badFont.fontSizePx = 1000;
    res = renderMath(QStringLiteral("x"), badFont, false);
    QVERIFY(!res.ok);

    MathStyle badDpi = style;
    badDpi.dpiScale = 0.0;
    res = renderMath(QStringLiteral("x"), badDpi, false);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("dpiScale")));
}

void TestMath::securityLimitsAndMacros()
{
    const MathStyle style = lightStyle(20);
    clearMathCache();

    // 递归宏定义实测会在 MicroTeX 内无限展开导致卡死，必须在进入排版器前拦截
    const QStringList recursiveInputs = {
        QStringLiteral("\\newcommand{\\a}{\\a}\\a"),
        QStringLiteral("\\renewcommand{\\a}{\\a}\\a"),
        QStringLiteral("\\def\\a{\\a}\\a"),
        QStringLiteral("\\DeclareMathOperator{\\a}{\\a}\\a")
    };
    for (const QString& input : recursiveInputs) {
        QElapsedTimer timer;
        timer.start();
        const MathResult res = renderMath(input, style, false);
        QVERIFY2(timer.elapsed() < 1000,
                 qPrintable(QStringLiteral("宏输入耗时 %1ms").arg(timer.elapsed())));
        QVERIFY(!res.ok);
        QVERIFY(res.image.isNull());
        QVERIFY2(res.error.contains(QStringLiteral("宏")) || res.error.contains(QStringLiteral("安全")),
                 qPrintable(res.error));
    }

    // 超长输入
    QElapsedTimer timer;
    timer.start();
    MathResult res = renderMath(QString(10000, QLatin1Char('x')), style, false);
    QVERIFY(timer.elapsed() < 500);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("过长")));

    // 命令数量上限
    res = renderMath(QStringLiteral("\\a ").repeated(600), style, false);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("命令过多")));

    // 花括号嵌套上限
    const QString deepBraces = QString(500, QLatin1Char('{')) + QStringLiteral("x")
                               + QString(500, QLatin1Char('}'));
    timer.restart();
    res = renderMath(deepBraces, style, false);
    QVERIFY(timer.elapsed() < 500);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("嵌套")));

    // 环境嵌套上限
    res = renderMath(QStringLiteral("\\begin{matrix}").repeated(40), style, false);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("环境")));
    QVERIFY(!res.error.isEmpty());

    // 控制字符
    res = renderMath(QStringLiteral("x") + QChar(0x01) + QStringLiteral("+1"), style, false);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("控制字符")));

    // 合法输入但输出尺寸超大：排版后、分配图像前拦截
    timer.restart();
    res = renderMath(QString(3000, QLatin1Char('x')), style, false);
    QVERIFY2(timer.elapsed() < 1500,
             qPrintable(QStringLiteral("超宽公式耗时 %1ms").arg(timer.elapsed())));
    QVERIFY(!res.ok);
    QVERIFY2(res.error.contains(QStringLiteral("尺寸")) || res.error.contains(QStringLiteral("过大")),
             qPrintable(res.error));

    // maxWidth 超过输出上限
    MathStyle wide = style;
    wide.dpiScale = 8.0;
    wide.maxWidth = 2000.0;
    res = renderMath(QStringLiteral("x"), wide, false);
    QVERIFY(!res.ok);
    QVERIFY(res.error.contains(QStringLiteral("宽度")) || res.error.contains(QStringLiteral("尺寸")));

    // 失败请求不应进入缓存
    QCOMPARE(mathCacheSize(), 0);
}

void TestMath::styleColorFontSizeDpi()
{
    const QString src = QStringLiteral("x^2 + y^2 = z^2 + \\frac{a}{b}");
    const MathStyle base = lightStyle(28);

    // 红色前景 + 白色背景
    MathStyle red = base;
    red.foreground = QColor(QStringLiteral("#D02020"));
    red.background = QColor(Qt::white);
    const MathResult redRes = renderMath(src, red, false);
    verifyValid(redRes, "red on white", 80, 20);
    QCOMPARE(redRes.image.pixelColor(0, 0), QColor(Qt::white));
    QVERIFY(nonBackgroundPixels(redRes.image, QColor(Qt::white)) > 200);
    QVERIFY(countPixelsNear(redRes.image, red.foreground, 45) > 100);
    saveShot(QStringLiteral("19_red_on_white.png"), redRes);

    // 深色主题
    MathStyle dark = base;
    dark.foreground = QColor(QStringLiteral("#F0F6FC"));
    dark.background = QColor(QStringLiteral("#111418"));
    const MathResult darkRes = renderMath(src, dark, false);
    verifyValid(darkRes, "dark theme", 80, 20);
    QCOMPARE(darkRes.image.pixelColor(0, 0), dark.background);
    QVERIFY(countPixelsNear(darkRes.image, dark.foreground, 45) > 100);
    saveShot(QStringLiteral("20_dark_theme.png"), darkRes);

    // 透明背景
    MathStyle transparent = base;
    transparent.background = QColor(Qt::transparent);
    const MathResult transRes = renderMath(src, transparent, false);
    verifyValid(transRes, "transparent", 60, 16);
    QCOMPARE(transRes.image.pixelColor(0, 0).alpha(), 0);
    QVERIFY(nonBackgroundPixels(transRes.image, QColor(Qt::transparent)) > 100);
    transRes.image.save(kShotDir + QStringLiteral("/21_transparent.png"));

    // 字号缩放
    MathStyle small = base;
    small.fontSizePx = 16;
    MathStyle large = base;
    large.fontSizePx = 32;
    const MathResult smallRes = renderMath(src, small, false);
    const MathResult largeRes = renderMath(src, large, false);
    verifyValid(smallRes, "font 16", 40, 10);
    verifyValid(largeRes, "font 32", 80, 20);
    QVERIFY(largeRes.image.height() > smallRes.image.height() * 3 / 2);
    QVERIFY(largeRes.image.width() > smallRes.image.width() * 3 / 2);

    // DPI 倍率：物理像素约 2 倍，逻辑像素一致（devicePixelRatio=2）
    MathStyle dpi1 = base;
    dpi1.dpiScale = 1.0;
    MathStyle dpi2 = base;
    dpi2.dpiScale = 2.0;
    const MathResult d1 = renderMath(src, dpi1, false);
    const MathResult d2 = renderMath(src, dpi2, false);
    verifyValid(d1, "dpi 1", 60, 16);
    verifyValid(d2, "dpi 2", 120, 32);
    QCOMPARE(d1.image.devicePixelRatio(), 1.0);
    QCOMPARE(d2.image.devicePixelRatio(), 2.0);
    QVERIFY(qAbs(d2.image.width() - d1.image.width() * 2) <= 2);
    QVERIFY(qAbs(d2.image.height() - d1.image.height() * 2) <= 2);
    saveShot(QStringLiteral("22_dpi2.png"), d2);
    saveShot(QStringLiteral("22_dpi1.png"), d1);
}

void TestMath::maxWidthWrapping()
{
    const MathStyle style = lightStyle(22);
    const QString longFormula = QStringLiteral(
        "a+b+c+d+e+f+g+h+i+j+k+l+m+n+o+p+q+r+s+t+u+v+w+x+y+z");

    const MathResult unwrapped = renderMath(longFormula, style, false);
    verifyValid(unwrapped, "unwrapped long", 200, 12);

    MathStyle wrappedInlineStyle = style;
    wrappedInlineStyle.maxWidth = 180.0;
    const MathResult wrappedInline = renderMath(longFormula, wrappedInlineStyle, false);
    verifyValid(wrappedInline, "wrapped inline", 60, 20);
    QVERIFY2(wrappedInline.image.width() <= 184,
             qPrintable(QStringLiteral("wrapped inline width=%1").arg(wrappedInline.image.width())));
    QVERIFY2(wrappedInline.image.height() > unwrapped.image.height(),
             qPrintable(QStringLiteral("wrapped h=%1 unwrapped h=%2")
                            .arg(wrappedInline.image.height())
                            .arg(unwrapped.image.height())));
    QCOMPARE(errorRedPixels(wrappedInline.image), 0);
    saveShot(QStringLiteral("23_wrap_inline.png"), wrappedInline);

    MathStyle displayBlockStyle = lightStyle(22);
    displayBlockStyle.maxWidth = 240.0;
    const MathResult displayBlock = renderMath(QStringLiteral("E = mc^2"), displayBlockStyle, true);
    verifyValid(displayBlock, "display block centered", 200, 16);
    QVERIFY2(qAbs(displayBlock.image.width() - 240) <= 2,
             qPrintable(QStringLiteral("display block width=%1").arg(displayBlock.image.width())));
    QCOMPARE(errorRedPixels(displayBlock.image), 0);
    saveShot(QStringLiteral("24_display_center_block.png"), displayBlock);
}

void TestMath::cacheConsistency()
{
    clearMathCache();
    QCOMPARE(mathCacheSize(), 0);

    const QString src = QStringLiteral("\\frac{a+b}{c-d} = \\sqrt{x}");
    const MathStyle style = lightStyle(24);

    const MathResult first = renderMath(src, style, false);
    verifyValid(first, "cache first", 40, 20);
    QCOMPARE(mathCacheSize(), 1);

    const MathResult second = renderMath(src, style, false);
    verifyValid(second, "cache second", 40, 20);
    QCOMPARE(mathCacheSize(), 1);
    QVERIFY(first.image == second.image);
    QCOMPARE(first.image.devicePixelRatio(), second.image.devicePixelRatio());

    MathStyle otherColor = style;
    otherColor.foreground = QColor(QStringLiteral("#0055CC"));
    const MathResult colored = renderMath(src, otherColor, false);
    verifyValid(colored, "cache other color", 40, 20);
    QCOMPARE(mathCacheSize(), 2);

    const MathResult display = renderMath(src, style, true);
    verifyValid(display, "cache display", 40, 20);
    QCOMPARE(mathCacheSize(), 3);

    MathStyle otherFont = style;
    otherFont.fontFamily = QStringLiteral("Serif");
    const MathResult fontRes = renderMath(src, otherFont, false);
    verifyValid(fontRes, "cache other font", 40, 20);
    QCOMPARE(mathCacheSize(), 4);

    MathStyle otherDpi = style;
    otherDpi.dpiScale = 2.0;
    const MathResult dpiRes = renderMath(src, otherDpi, false);
    verifyValid(dpiRes, "cache other dpi", 80, 40);
    QCOMPARE(mathCacheSize(), 5);

    MathStyle otherWidth = style;
    otherWidth.maxWidth = 300.0;
    const MathResult widthRes = renderMath(src, otherWidth, false);
    verifyValid(widthRes, "cache other width", 40, 20);
    QCOMPARE(mathCacheSize(), 6);

    clearMathCache();
    QCOMPARE(mathCacheSize(), 0);
    const MathResult again = renderMath(src, style, false);
    verifyValid(again, "cache after clear", 40, 20);
    QCOMPARE(mathCacheSize(), 1);
    QVERIFY(first.image == again.image);
}

void TestMath::performanceTiming()
{
    const MathStyle style = lightStyle(24);
    struct Case {
        const char* name;
        QString src;
        bool display;
    };
    const QList<Case> cases = {
        {"E=mc^2", QStringLiteral("E = mc^2"), false},
        {"quadratic", QStringLiteral("x = \\frac{-b \\pm \\sqrt{b^2 - 4ac}}{2a}"), false},
        {"gaussian", QStringLiteral("\\int_{-\\infty}^{\\infty} e^{-x^2}\\,dx = \\sqrt{\\pi}"), true},
        {"matrix", QStringLiteral("\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}"), true},
        {"taylor", QStringLiteral("\\sin x = \\sum_{n=0}^{\\infty} \\frac{(-1)^n x^{2n+1}}{(2n+1)!}"), true}
    };

    qint64 totalUs = 0;
    for (const Case& c : cases) {
        clearMathCache();
        QElapsedTimer timer;
        timer.start();
        const MathResult res = renderMath(c.src, style, c.display);
        const qint64 us = timer.nsecsElapsed() / 1000;
        totalUs += us;
        verifyValid(res, c.name, 20, 10);
        qInfo().noquote() << QStringLiteral("renderMath %1: %2 us, %3x%4")
                                 .arg(QString::fromLatin1(c.name))
                                 .arg(us)
                                 .arg(res.image.width())
                                 .arg(res.image.height());
        QVERIFY2(us < 1000 * 1000,
                 qPrintable(QStringLiteral("%1 渲染耗时 %2ms 超过 1000ms")
                                .arg(QString::fromLatin1(c.name))
                                .arg(us / 1000)));
    }
    QVERIFY2(totalUs < 5 * 1000 * 1000,
             qPrintable(QStringLiteral("5 个常用公式总耗时 %1ms 超过 5000ms").arg(totalUs / 1000)));

    // 缓存命中应明显快于首次渲染
    clearMathCache();
    const QString cachedSrc = QStringLiteral("\\sum_{k=1}^{n} k^3 = \\left(\\frac{n(n+1)}{2}\\right)^2");
    verifyValid(renderMath(cachedSrc, style, true), "cache warm", 80, 20);
    QElapsedTimer hitTimer;
    hitTimer.start();
    for (int i = 0; i < 100; ++i) {
        const MathResult res = renderMath(cachedSrc, style, true);
        QVERIFY(res.ok);
    }
    const qint64 hitUs = hitTimer.nsecsElapsed() / 1000;
    qInfo().noquote() << QStringLiteral("100 cached renderMath: %1 us").arg(hitUs);
    QVERIFY2(hitUs < 1000 * 1000,
             qPrintable(QStringLiteral("100 次缓存命中耗时 %1us 超过 1000ms").arg(hitUs)));
}

QTEST_MAIN(TestMath)
#include "test_math.moc"
