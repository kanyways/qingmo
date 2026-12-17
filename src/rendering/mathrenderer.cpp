// QingMo - LaTeX 数学公式真排版渲染实现（MicroTeX 封装）
#include "rendering/mathrenderer.h"

#include "box/box_single.h"
#include "core/formula.h"
#include "latex.h"
#include "platform/qt/graphic_qt.h"
#include "render.h"
#include "utils/enums.h"

#include <QCache>
#include <QCoreApplication>
#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPen>
#include <QSet>
#include <QStringList>

#include <cmath>
#include <exception>
#include <memory>
#include <string>

// Qt 资源初始化必须在全局命名空间调用，确保静态库中的 qrc 对象被链接器保留。
static void qingmoInitMicrotexResources()
{
    Q_INIT_RESOURCE(microtex_res);
}

namespace qingmo {
namespace {

constexpr int kMaxSourceLength = 4096;
constexpr int kMaxBraceDepth = 64;
constexpr int kMaxEnvironmentDepth = 32;
constexpr int kMaxCommands = 512;
constexpr int kMaxImageDimension = 8192;
constexpr qint64 kMaxImagePixels = 16LL * 1024 * 1024;
constexpr int kCacheMaxCostBytes = 64 * 1024 * 1024;
constexpr int kCacheEntryOverhead = 4096;

QMutex g_mathMutex;
QCache<QString, QImage> g_mathCache;
bool g_cacheConfigured = false;
bool g_mathInitialized = false;
QString g_initError;

const QColor &defaultForeground()
{
    static const QColor c(QStringLiteral("#1F2328"));
    return c;
}

/** 规范化前景色：无效颜色回退默认色，透明前景按不透明处理（MicroTeX 视透明为默认黑）。 */
QColor normalizedForeground(const MathStyle& style)
{
    QColor fg = style.foreground.isValid() ? style.foreground : defaultForeground();
    if (fg.alpha() == 0)
        fg.setAlpha(255);
    return fg;
}

/** 规范化背景色：无效颜色按透明处理。 */
QColor normalizedBackground(const MathStyle& style)
{
    return style.background.isValid() ? style.background : QColor(Qt::transparent);
}

void configureCacheLocked()
{
    if (!g_cacheConfigured) {
        g_mathCache.setMaxCost(kCacheMaxCostBytes);
        g_cacheConfigured = true;
    }
}

/**
 * 确保 MicroTeX 已初始化（调用方需持有 g_mathMutex）。
 * 资源路径固定为 Qt 资源 ":/res"，字体与扩展字母 XML 均内嵌，无需部署外部目录。
 */
bool ensureInitializedLocked(QString* errorOut)
{
    configureCacheLocked();
    if (g_mathInitialized)
        return true;

    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        if (errorOut)
            *errorOut = QStringLiteral("公式渲染需要 Qt GUI 应用环境");
        return false;
    }

    if (g_initError.isEmpty()) {
        qingmoInitMicrotexResources();
        if (!QFile::exists(QStringLiteral(":/res/fonts/latin/cmr10.ttf"))) {
            g_initError = QStringLiteral("内置公式字体资源缺失");
        } else {
            try {
                tex::LaTeX::init(":/res");
                if (tex::LaTeX::getResRootPath() != ":/res") {
                    g_initError = QStringLiteral("公式资源路径初始化失败");
                } else {
                    g_mathInitialized = true;
                }
            } catch (const std::exception& e) {
                g_initError = QStringLiteral("公式渲染初始化失败：%1")
                                  .arg(QString::fromUtf8(e.what()));
            } catch (...) {
                g_initError = QStringLiteral("公式渲染初始化失败：未知异常");
            }
        }
    }

    if (!g_mathInitialized && errorOut)
        *errorOut = g_initError;
    return g_mathInitialized;
}

/** 单遍解码常见 HTML 转义实体，避免二次解码（&amp;lt; 保持为 &lt;）。 */
QString decodeHtmlEntities(const QString& input)
{
    if (!input.contains(QLatin1Char('&')))
        return input;

    QString out;
    out.reserve(input.size());
    const int n = input.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = input.at(i);
        if (c != QLatin1Char('&')) {
            out += c;
            continue;
        }
        const int semi = input.indexOf(QLatin1Char(';'), i + 1);
        if (semi > i && semi - i <= 8) {
            const QString entity = input.mid(i + 1, semi - i - 1);
            if (entity == QLatin1String("lt")) {
                out += QLatin1Char('<');
                i = semi;
                continue;
            }
            if (entity == QLatin1String("gt")) {
                out += QLatin1Char('>');
                i = semi;
                continue;
            }
            if (entity == QLatin1String("amp")) {
                out += QLatin1Char('&');
                i = semi;
                continue;
            }
            if (entity == QLatin1String("quot")) {
                out += QLatin1Char('"');
                i = semi;
                continue;
            }
            if (entity == QLatin1String("nbsp")) {
                out += QLatin1Char(' ');
                i = semi;
                continue;
            }
            if (entity == QLatin1String("#39") || entity == QLatin1String("#x27")
                || entity == QLatin1String("#X27")) {
                out += QLatin1Char('\'');
                i = semi;
                continue;
            }
        }
        out += c;
    }
    return out;
}

/** Unicode 希腊字母到内置 LaTeX 命令的映射（不依赖已移除的 GPL 希腊字体包）。 */
const char* greekLatexReplacement(ushort u)
{
    switch (u) {
    case 0x0391: return "A";
    case 0x0392: return "B";
    case 0x0393: return "\\Gamma";
    case 0x0394: return "\\Delta";
    case 0x0395: return "E";
    case 0x0396: return "Z";
    case 0x0397: return "H";
    case 0x0398: return "\\Theta";
    case 0x0399: return "I";
    case 0x039A: return "K";
    case 0x039B: return "\\Lambda";
    case 0x039C: return "M";
    case 0x039D: return "N";
    case 0x039E: return "\\Xi";
    case 0x039F: return "O";
    case 0x03A0: return "\\Pi";
    case 0x03A1: return "P";
    case 0x03A3: return "\\Sigma";
    case 0x03A4: return "T";
    case 0x03A5: return "\\Upsilon";
    case 0x03A6: return "\\Phi";
    case 0x03A7: return "X";
    case 0x03A8: return "\\Psi";
    case 0x03A9: return "\\Omega";
    case 0x03B1: return "\\alpha";
    case 0x03B2: return "\\beta";
    case 0x03B3: return "\\gamma";
    case 0x03B4: return "\\delta";
    case 0x03B5: return "\\varepsilon";
    case 0x03B6: return "\\zeta";
    case 0x03B7: return "\\eta";
    case 0x03B8: return "\\theta";
    case 0x03B9: return "\\iota";
    case 0x03BA: return "\\kappa";
    case 0x03BB: return "\\lambda";
    case 0x03BC: return "\\mu";
    case 0x03BD: return "\\nu";
    case 0x03BE: return "\\xi";
    case 0x03BF: return "o";
    case 0x03C0: return "\\pi";
    case 0x03C1: return "\\rho";
    case 0x03C2: return "\\varsigma";
    case 0x03C3: return "\\sigma";
    case 0x03C4: return "\\tau";
    case 0x03C5: return "\\upsilon";
    case 0x03C6: return "\\varphi";
    case 0x03C7: return "\\chi";
    case 0x03C8: return "\\psi";
    case 0x03C9: return "\\omega";
    case 0x03D0: return "\\beta";
    case 0x03D1: return "\\vartheta";
    case 0x03D5: return "\\phi";
    case 0x03D6: return "\\varpi";
    case 0x03F0: return "\\varkappa";
    case 0x03F1: return "\\varrho";
    case 0x03F5: return "\\epsilon";
    default: return nullptr;
    }
}

QString mapUnicodeGreek(const QString& input)
{
    bool needsMap = false;
    for (QChar c : input) {
        const ushort u = c.unicode();
        if (u >= 0x0370 && u <= 0x03FF) {
            needsMap = true;
            break;
        }
    }
    if (!needsMap)
        return input;

    QString out;
    out.reserve(input.size() + 16);
    for (QChar c : input) {
        const char* rep = greekLatexReplacement(c.unicode());
        if (rep == nullptr) {
            out += c;
            continue;
        }
        if (rep[0] == '\\') {
            out += QLatin1Char('\\');
            out += QLatin1String(rep + 1);
            out += QLatin1Char(' ');
        } else {
            out += QLatin1String(rep);
        }
    }
    return out;
}

/** 剥离外层数学分隔符；空白与换行统一为空格，去除首尾空白。 */
QString normalizeSource(const QString& raw)
{
    QString s = raw.trimmed();
    if (s.size() >= 4 && s.startsWith(QLatin1String("$$")) && s.endsWith(QLatin1String("$$")))
        s = s.mid(2, s.size() - 4).trimmed();
    else if (s.size() >= 2 && s.startsWith(QLatin1Char('$')) && s.endsWith(QLatin1Char('$')))
        s = s.mid(1, s.size() - 2).trimmed();
    else if (s.size() >= 4 && s.startsWith(QLatin1String("\\[")) && s.endsWith(QLatin1String("\\]")))
        s = s.mid(2, s.size() - 4).trimmed();
    else if (s.size() >= 4 && s.startsWith(QLatin1String("\\(")) && s.endsWith(QLatin1String("\\)")))
        s = s.mid(2, s.size() - 4).trimmed();

    s = decodeHtmlEntities(s);
    s.replace(QLatin1Char('\r'), QLatin1Char(' '));
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    s.replace(QLatin1Char('\t'), QLatin1Char(' '));
    s = mapUnicodeGreek(s);
    return s.trimmed();
}

bool isAsciiLetter(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
}

/**
 * 安全检查与复杂度上限。
 *
 * 实测 MicroTeX 对 \newcommand 递归定义会无限展开并卡死，
 * 因此在进入排版器前拦截所有宏定义/重定义命令；同时限制长度、花括号深度、
 * 环境嵌套深度与命令数量，防止恶意输入消耗过多时间或内存。
 */
bool validateSource(const QString& src, QString* error)
{
    if (src.isEmpty()) {
        if (error)
            *error = QStringLiteral("公式为空");
        return false;
    }
    if (src.size() > kMaxSourceLength) {
        if (error)
            *error = QStringLiteral("公式过长（最多 %1 个字符）").arg(kMaxSourceLength);
        return false;
    }
    for (QChar c : src) {
        const ushort u = c.unicode();
        if (u < 0x20 || u == 0x7f) {
            if (error)
                *error = QStringLiteral("公式包含不支持的控制字符");
            return false;
        }
    }

    static const QSet<QString> blockedMacros = {
        QStringLiteral("newcommand"), QStringLiteral("renewcommand"),
        QStringLiteral("providecommand"), QStringLiteral("newenvironment"),
        QStringLiteral("renewenvironment"), QStringLiteral("def"),
        QStringLiteral("edef"), QStringLiteral("gdef"), QStringLiteral("xdef"),
        QStringLiteral("let"), QStringLiteral("futurelet"),
        QStringLiteral("DeclareMathOperator")
    };

    int braceDepth = 0;
    int envDepth = 0;
    int commandCount = 0;
    const int n = src.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = src.at(i);
        if (c == QLatin1Char('{')) {
            ++braceDepth;
            if (braceDepth > kMaxBraceDepth) {
                if (error)
                    *error = QStringLiteral("公式嵌套层级过深（最多 %1 层花括号）").arg(kMaxBraceDepth);
                return false;
            }
            continue;
        }
        if (c == QLatin1Char('}')) {
            if (braceDepth > 0)
                --braceDepth;
            continue;
        }
        if (c == QLatin1Char('\\')) {
            ++commandCount;
            if (commandCount > kMaxCommands) {
                if (error)
                    *error = QStringLiteral("公式命令过多（最多 %1 条）").arg(kMaxCommands);
                return false;
            }
            int j = i + 1;
            while (j < n && isAsciiLetter(src.at(j)))
                ++j;
            if (j == i + 1) {
                // 单字符命令（\\、\,、\{ 等）；跳过被转义的下一字符
                if (i + 1 < n)
                    ++i;
                continue;
            }
            const QString cmd = src.mid(i + 1, j - i - 1);
            if (blockedMacros.contains(cmd)) {
                if (error)
                    *error = QStringLiteral("不支持宏定义命令 \\%1（安全限制：禁止递归展开）").arg(cmd);
                return false;
            }
            if (cmd == QLatin1String("begin")) {
                ++envDepth;
                if (envDepth > kMaxEnvironmentDepth) {
                    if (error)
                        *error = QStringLiteral("公式环境嵌套过深（最多 %1 层）")
                                     .arg(kMaxEnvironmentDepth);
                    return false;
                }
            } else if (cmd == QLatin1String("end")) {
                if (envDepth > 0)
                    --envDepth;
            }
            i = j - 1;
        }
    }
    return true;
}

QString makeCacheKey(const QString& src, const MathStyle& style, bool displayMode)
{
    const QColor fg = normalizedForeground(style);
    const QColor bg = normalizedBackground(style);
    const qreal maxWidth = style.maxWidth > 0.0 ? style.maxWidth : 0.0;

    QString key;
    key.reserve(src.size() + style.fontFamily.size() + 96);
    key += displayMode ? QLatin1String("D|") : QLatin1String("I|");
    key += QString::number(fg.rgba(), 16);
    key += QLatin1Char('|');
    key += QString::number(bg.rgba(), 16);
    key += QLatin1Char('|');
    key += QString::number(style.fontFamily.size());
    key += QLatin1Char(':');
    key += style.fontFamily;
    key += QLatin1Char('|');
    key += QString::number(style.fontSizePx);
    key += QLatin1Char('|');
    key += QString::number(style.dpiScale, 'g', 17);
    key += QLatin1Char('|');
    key += QString::number(maxWidth, 'g', 17);
    key += QLatin1Char('|');
    key += QString::number(src.size());
    key += QLatin1Char(':');
    key += src;
    return key;
}

bool validateStyle(const MathStyle& style, QString* error)
{
    if (style.fontSizePx < 6 || style.fontSizePx > 512) {
        if (error)
            *error = QStringLiteral("字号必须在 6 到 512 像素之间");
        return false;
    }
    if (!(style.dpiScale >= 0.25 && style.dpiScale <= 8.0)) {
        if (error)
            *error = QStringLiteral("dpiScale 必须在 0.25 到 8.0 之间");
        return false;
    }
    if (style.maxWidth > 0.0) {
        const qreal maxLogicalWidth = static_cast<qreal>(kMaxImageDimension) / style.dpiScale;
        if (style.maxWidth > maxLogicalWidth) {
            if (error)
                *error = QStringLiteral("最大宽度过大（超过输出尺寸上限）");
            return false;
        }
    }
    return true;
}

/** 解析异常时的降级输出：按当前样式绘制公式原文，保证不崩溃、不空白。 */
QImage renderPlainFallback(const QString& source, const MathStyle& style)
{
    const QColor fg = normalizedForeground(style);
    const QColor bg = normalizedBackground(style);
    const qreal dpr = style.dpiScale;
    const int fontPx = style.fontSizePx;

    QFont font;
    if (!style.fontFamily.isEmpty())
        font.setFamily(style.fontFamily);
    font.setStyleHint(QFont::Serif);
    font.setPixelSize(fontPx);
    const QFontMetricsF fm(font);

    const qreal padding = qMax<qreal>(4.0, fontPx * 0.35);
    QStringList lines;
    if (style.maxWidth > 0.0) {
        const qreal limit = qMax<qreal>(fontPx, style.maxWidth - 2.0 * padding);
        QString line;
        for (QChar ch : source) {
            const QString candidate = line + ch;
            if (!line.isEmpty() && fm.horizontalAdvance(candidate) > limit) {
                lines << line;
                line = QString(ch);
            } else {
                line = candidate;
            }
        }
        lines << line;
    } else {
        lines = source.split(QLatin1Char('\n'));
    }

    qreal textWidth = 1.0;
    for (const QString& line : lines)
        textWidth = qMax(textWidth, fm.horizontalAdvance(line));
    const qreal lineHeight = qMax<qreal>(1.0, fm.lineSpacing());
    const qreal logicalW = textWidth + 2.0 * padding;
    const qreal logicalH = lineHeight * qMax(1, lines.size()) + 2.0 * padding;
    const int physicalW = qMax(1, static_cast<int>(std::ceil(logicalW * dpr)));
    const int physicalH = qMax(1, static_cast<int>(std::ceil(logicalH * dpr)));
    if (physicalW > kMaxImageDimension || physicalH > kMaxImageDimension
        || static_cast<qint64>(physicalW) * physicalH > kMaxImagePixels) {
        return QImage();
    }

    QImage image(physicalW, physicalH, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(bg);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setFont(font);
    painter.setPen(QPen(fg));
    for (int i = 0; i < lines.size(); ++i) {
        const qreal y = padding + i * lineHeight + fm.ascent();
        painter.drawText(QPointF(padding, y), lines.at(i));
    }
    painter.end();
    return image;
}

} // namespace

bool mathRendererAvailable()
{
    QMutexLocker locker(&g_mathMutex);
    return ensureInitializedLocked(nullptr);
}

void clearMathCache()
{
    QMutexLocker locker(&g_mathMutex);
    configureCacheLocked();
    g_mathCache.clear();
}

int mathCacheSize()
{
    QMutexLocker locker(&g_mathMutex);
    configureCacheLocked();
    return g_mathCache.size();
}

QStringList supportedMathConstructs()
{
    return QStringList()
        << QStringLiteral("$...$") << QStringLiteral("$$...$$")
        << QStringLiteral("^{}") << QStringLiteral("_{}")
        << QStringLiteral("\\frac") << QStringLiteral("\\dfrac") << QStringLiteral("\\tfrac")
        << QStringLiteral("\\sqrt") << QStringLiteral("\\sqrt[n]{}")
        << QStringLiteral("\\alpha...\\omega")
        << QStringLiteral("\\times") << QStringLiteral("\\cdot") << QStringLiteral("\\pm")
        << QStringLiteral("\\le") << QStringLiteral("\\ge") << QStringLiteral("\\ne")
        << QStringLiteral("\\approx") << QStringLiteral("\\equiv") << QStringLiteral("\\to")
        << QStringLiteral("\\Rightarrow") << QStringLiteral("\\in") << QStringLiteral("\\infty")
        << QStringLiteral("\\partial") << QStringLiteral("\\nabla") << QStringLiteral("\\ldots")
        << QStringLiteral("\\sum") << QStringLiteral("\\prod") << QStringLiteral("\\int")
        << QStringLiteral("\\sin") << QStringLiteral("\\cos") << QStringLiteral("\\log")
        << QStringLiteral("\\ln") << QStringLiteral("\\lim") << QStringLiteral("\\max")
        << QStringLiteral("\\min")
        << QStringLiteral("\\text{}") << QStringLiteral("\\mathrm{}")
        << QStringLiteral("\\mathbf{}") << QStringLiteral("\\mathbb{}")
        << QStringLiteral("\\begin{pmatrix}") << QStringLiteral("\\begin{bmatrix}")
        << QStringLiteral("\\begin{matrix}") << QStringLiteral("\\begin{cases}")
        << QStringLiteral("\\begin{aligned}") << QStringLiteral("\\left...\\right");
}

MathResult renderMath(const QString& latex, const MathStyle& style, bool displayMode)
{
    QMutexLocker locker(&g_mathMutex);

    configureCacheLocked();

    QString error;
    if (!validateStyle(style, &error))
        return {false, QImage(), error};

    const QString source = normalizeSource(latex);
    if (!validateSource(source, &error))
        return {false, QImage(), error};

    if (!ensureInitializedLocked(&error))
        return {false, QImage(), error};

    const QString cacheKey = makeCacheKey(source, style, displayMode);
    if (const QImage* cached = g_mathCache.object(cacheKey))
        return {true, *cached, QString()};

    const QColor fg = normalizedForeground(style);
    const QColor bg = normalizedBackground(style);
    const qreal dpr = style.dpiScale;
    const qreal maxWidth = style.maxWidth > 0.0 ? style.maxWidth : 0.0;

    QImage resultImage;
    QString renderError;

    try {
        const std::string family =
            style.fontFamily.isEmpty() ? std::string("Serif") : style.fontFamily.toStdString();
        tex::TextRenderingBox::setFont(family);

        tex::Formula formula;
        formula.setLaTeX(source.toStdWString());

        tex::TeXRenderBuilder builder;
        builder.setStyle(displayMode ? tex::TexStyle::display : tex::TexStyle::text)
            .setTextSize(static_cast<float>(style.fontSizePx))
            .setForeground(static_cast<tex::color>(fg.rgba()));
        if (maxWidth > 0.0) {
            builder.setWidth(tex::UnitType::pixel,
                             static_cast<float>(maxWidth),
                             displayMode ? tex::Alignment::center : tex::Alignment::left);
            builder.setIsMaxWidth(!displayMode);
            builder.setLineSpace(tex::UnitType::pixel,
                                 static_cast<float>(style.fontSizePx) / 3.0f);
        }

        std::unique_ptr<tex::TeXRender> render(builder.build(formula));
        if (!render) {
            renderError = QStringLiteral("公式排版失败");
        } else {
            const int logicalW = render->getWidth();
            const int logicalH = render->getHeight();
            if (logicalW <= 0 || logicalH <= 0) {
                renderError = QStringLiteral("公式排版结果为空");
            } else {
                const int physicalW = qMax(1, static_cast<int>(std::ceil(logicalW * dpr)));
                const int physicalH = qMax(1, static_cast<int>(std::ceil(logicalH * dpr)));
                if (physicalW > kMaxImageDimension || physicalH > kMaxImageDimension
                    || static_cast<qint64>(physicalW) * physicalH > kMaxImagePixels) {
                    return {false, QImage(),
                            QStringLiteral("公式渲染尺寸过大（%1×%2 像素），已拒绝")
                                .arg(physicalW)
                                .arg(physicalH)};
                }

                QImage image(physicalW, physicalH, QImage::Format_ARGB32_Premultiplied);
                image.setDevicePixelRatio(dpr);
                image.fill(bg);

                QPainter painter(&image);
                painter.setRenderHint(QPainter::Antialiasing, true);
                painter.setRenderHint(QPainter::TextAntialiasing, true);
                tex::Graphics2D_qt g2(&painter);
                render->draw(g2, 0, 0);
                painter.end();

                resultImage = image;
            }
        }
    } catch (const std::exception& e) {
        renderError = QStringLiteral("公式解析异常：%1").arg(QString::fromUtf8(e.what()));
    } catch (...) {
        renderError = QStringLiteral("公式解析异常：未知错误");
    }

    if (resultImage.isNull()) {
        // 解析/排版异常时降级为原文图像，确保未知命令或畸形语法不崩溃、不空白
        const QImage fallback = renderPlainFallback(source, style);
        if (fallback.isNull())
            return {false, QImage(), renderError.isEmpty() ? QStringLiteral("公式渲染失败") : renderError};
        resultImage = fallback;
        if (!renderError.isEmpty())
            renderError.clear();
    }

    g_mathCache.insert(cacheKey,
                       new QImage(resultImage),
                       qMax(kCacheEntryOverhead, static_cast<int>(resultImage.sizeInBytes())));
    return {true, resultImage, QString()};
}

} // namespace qingmo
