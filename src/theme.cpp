// QingMo - 配色主题实现（23 套内置主题 + 现代界面样式）
#include "theme.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPolygonF>
#include <QStandardPaths>
#include <QStringList>
#include <QtMath>

namespace qingmo {

namespace {

QString hex(const QColor& c)
{
    return c.name(QColor::HexRgb);
}

QString rgba(const QColor& c, int alpha)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(alpha);
}

/**
 * 生成并缓存 QCheckBox 选中态对勾位图，返回 QSS image 声明。
 * Qt 样式表不支持数据 URI 或矢量画笔，只能用图像文件绘制对勾；位图按颜色缓存到应用缓存目录。
 * 写入失败时返回空串（选中态仍保留强调色底，仅缺对勾）。
 */
QString checkGlyphImageRule(const QColor& color)
{
    if (!color.isValid()) {
        return QString();
    }
    QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheRoot.isEmpty()) {
        cacheRoot = QDir::tempPath() + QStringLiteral("/qingmo-cache");
    }
    const QString glyphDir = QDir(cacheRoot).filePath(QStringLiteral("glyphs"));
    if (!QDir().mkpath(glyphDir)) {
        return QString();
    }
    const QString filePath =
        QDir(glyphDir).filePath(QStringLiteral("check-%1.png").arg(color.name(QColor::HexRgb).mid(1)));
    if (!QFileInfo::exists(filePath)) {
        QImage image(32, 32, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF({QPointF(7.0, 16.5), QPointF(13.5, 23.0), QPointF(25.0, 10.5)}));
        painter.end();
        const QString tempPath = filePath + QStringLiteral(".tmp%1")
                                              .arg(QCoreApplication::applicationPid());
        if (image.save(tempPath, "PNG")) {
            QFile::remove(filePath);
            QFile::rename(tempPath, filePath);
        }
    }
    if (!QFileInfo::exists(filePath)) {
        return QString();
    }
    return QStringLiteral("image: url(\"%1\");").arg(QDir::cleanPath(filePath));
}

/**
 * 生成并缓存 QComboBox 下拉箭头位图，返回 QSS image 声明。
 * 统一下拉箭头视觉，避免不同平台/主题下原生箭头明暗与线条粗细不一致。
 */
QString comboArrowImageRule(const QColor& color)
{
    if (!color.isValid()) {
        return QString();
    }
    QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheRoot.isEmpty()) {
        cacheRoot = QDir::tempPath() + QStringLiteral("/qingmo-cache");
    }
    const QString glyphDir = QDir(cacheRoot).filePath(QStringLiteral("glyphs"));
    if (!QDir().mkpath(glyphDir)) {
        return QString();
    }
    const QString filePath =
        QDir(glyphDir).filePath(QStringLiteral("combo-arrow-%1.png").arg(color.name(QColor::HexRgb).mid(1)));
    if (!QFileInfo::exists(filePath)) {
        QImage image(32, 32, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, 3.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(
            QPolygonF({QPointF(7.5, 11.5), QPointF(16.0, 20.0), QPointF(24.5, 11.5)}));
        painter.end();
        const QString tempPath = filePath + QStringLiteral(".tmp%1")
                                              .arg(QCoreApplication::applicationPid());
        if (image.save(tempPath, "PNG")) {
            QFile::remove(filePath);
            QFile::rename(tempPath, filePath);
        }
    }
    if (!QFileInfo::exists(filePath)) {
        return QString();
    }
    return QStringLiteral("image: url(\"%1\");").arg(QDir::cleanPath(filePath));
}

/** 将 sRGB 通道值线性化，用于计算相对亮度。 */
qreal linearizeChannel(int channel)
{
    const qreal value = channel / 255.0;
    return value <= 0.03928 ? value / 12.92 : qPow((value + 0.055) / 1.055, 2.4);
}

/** 计算颜色的相对亮度（WCAG 2.x）。 */
qreal relativeLuminance(const QColor& color)
{
    return 0.2126 * linearizeChannel(color.red())
        + 0.7152 * linearizeChannel(color.green())
        + 0.0722 * linearizeChannel(color.blue());
}

/** 将带 alpha 的前景色按 sRGB 合成到不透明背景上。 */
QColor compositeOver(const QColor& foreground, const QColor& background)
{
    QColor fg = foreground.toRgb();
    const QColor bg = background.toRgb();
    if (fg.alpha() >= 255) {
        fg.setAlpha(255);
        return fg;
    }
    const qreal alpha = qBound<qreal>(0.0, fg.alphaF(), 1.0);
    return QColor(qRound(fg.red() * alpha + bg.red() * (1.0 - alpha)),
                  qRound(fg.green() * alpha + bg.green() * (1.0 - alpha)),
                  qRound(fg.blue() * alpha + bg.blue() * (1.0 - alpha)));
}

/** 在纯白与深色文字之间挑选与背景对比度更高的前景色。 */
QColor bestTextOnColor(const QColor& background)
{
    const QColor light(Qt::white);
    const QColor dark(QStringLiteral("#1F2328"));
    return contrastRatio(light, background) >= contrastRatio(dark, background) ? light : dark;
}

/** 按比例混合两种不透明颜色（t=0 返回 a，t=1 返回 b）。 */
/** 从候选字体列表中选择当前系统已安装的第一个字体族；均未安装时回退最后一项。 */
QString pickFamily(const QStringList& candidates)
{
    if (QGuiApplication::instance()) {
        const QStringList families = QFontDatabase().families();
        for (const QString& candidate : candidates) {
            for (const QString& family : families) {
                if (family.compare(candidate, Qt::CaseInsensitive) == 0) {
                    return family;
                }
            }
        }
    }
    return candidates.isEmpty() ? QStringLiteral("Noto Sans CJK SC") : candidates.last();
}

/** CSS 字体族字面量（加双引号）。 */
QString cssFamily(const QString& family)
{
    QString escaped = family;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"%1\"").arg(escaped);
}

QString sansCjkFamily()
{
    return pickFamily({QStringLiteral("Noto Sans CJK SC"), QStringLiteral("Noto Sans SC"),
                       QStringLiteral("Microsoft YaHei"), QStringLiteral("PingFang SC"),
                       QStringLiteral("WenQuanYi Micro Hei"), QStringLiteral("Noto Sans CJK SC")});
}

QString serifCjkFamily()
{
    return pickFamily({QStringLiteral("Source Han Serif CN"), QStringLiteral("Noto Serif CJK SC"),
                       QStringLiteral("Noto Serif SC"), QStringLiteral("Songti SC"),
                       QStringLiteral("SimSun"), QStringLiteral("Noto Serif CJK SC")});
}

QString monoFamily()
{
    return pickFamily({QStringLiteral("JetBrains Mono"), QStringLiteral("SF Mono"),
                       QStringLiteral("Menlo"), QStringLiteral("Consolas"),
                       QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Noto Sans Mono CJK SC")});
}

QColor mixColors(const QColor& a, const QColor& b, qreal t)
{
    const qreal clamped = qBound<qreal>(0.0, t, 1.0);
    auto mixChannel = [clamped](int x, int y) {
        return qRound(x + (y - x) * clamped);
    };
    return QColor(mixChannel(a.red(), b.red()),
                  mixChannel(a.green(), b.green()),
                  mixChannel(a.blue(), b.blue()),
                  qRound(a.alpha() + (b.alpha() - a.alpha()) * clamped));
}

Theme buildSimple()
{
    Theme t;
    t.id = QStringLiteral("simple");
    t.name = QStringLiteral("简约");
    t.dark = false;
    t.centeredH1 = true;
    t.windowBg = QColor("#F4F5F7");
    t.panelBg = QColor("#FFFFFF");
    t.sidebarBg = QColor("#F7F8FA");
    t.editorBg = QColor("#FFFFFF");
    t.previewBg = QColor("#FFFFFF");
    t.border = QColor("#E3E5E8");
    t.text = QColor("#1F2328");
    t.muted = QColor("#676F79");
    t.accent = QColor("#085DC2");
    t.hover = QColor("#EBEEF2");
    t.selection = QColor("#DDF4FF");
    t.editorText = QColor("#1F2328");
    t.editorSelection = QColor("#B6E3FF");
    t.lineNumberBg = QColor("#FFFFFF");
    t.lineNumberText = QColor("#B0B7C3");
    t.lineNumberCurrent = QColor("#085DC2");
    t.currentLine = QColor("#F6F8FA");
    t.previewText = QColor("#1F2328");
    t.previewMuted = QColor("#676F79");
    t.previewCodeBg = QColor("#F6F8FA");
    t.previewBorder = QColor("#D0D7DE");
    t.previewQuote = QColor("#676F79");
    t.previewHeading = QColor("#111827");
    t.mdHeading = QColor("#111827");
    t.mdCode = QColor("#0550AE");
    t.mdCodeBg = QColor("#F6F8FA");
    t.mdQuote = QColor("#676F79");
    t.mdListMarker = QColor("#1F2328");
    t.mdLink = QColor("#085DC2");
    t.mdEmphasis = QColor("#1F2328");
    t.mdInlineCode = QColor("#0550AE");
    t.mdInlineCodeBg = QColor("#F6F8FA");
    return t;
}

Theme buildPaper()
{
    Theme t;
    t.id = QStringLiteral("paper");
    t.name = QStringLiteral("青墨·纸白");
    t.dark = false;
    t.windowBg = QColor("#F5F6F8");
    t.panelBg = QColor("#FFFFFF");
    t.sidebarBg = QColor("#F0F2F5");
    t.editorBg = QColor("#FFFFFF");
    t.previewBg = QColor("#FFFFFF");
    t.border = QColor("#E2E5EA");
    t.text = QColor("#1E232A");
    t.muted = QColor("#666E7C");
    t.accent = QColor("#0C657D");
    t.hover = QColor("#EBEEF2");
    t.selection = QColor("#D9E6EE");
    t.editorText = QColor("#20252C");
    t.editorSelection = QColor("#CFE3F1");
    t.lineNumberBg = QColor("#F8F9FB");
    t.lineNumberText = QColor("#A6AEBB");
    t.lineNumberCurrent = QColor("#0C657D");
    t.currentLine = QColor("#F4F8FA");
    t.previewText = QColor("#20252C");
    t.previewMuted = QColor("#666E7C");
    t.previewCodeBg = QColor("#F4F6F8");
    t.previewBorder = QColor("#E3E7EC");
    t.previewQuote = QColor("#0C657D");
    t.previewHeading = QColor("#111827");
    t.mdHeading = QColor("#0F5D7A");
    t.mdCode = QColor("#2F6F5E");
    t.mdCodeBg = QColor("#F3F6F5");
    t.mdQuote = QColor("#666E7C");
    t.mdListMarker = QColor("#0C657D");
    t.mdLink = QColor("#2563EB");
    t.mdEmphasis = QColor("#7C3AED");
    t.mdInlineCode = QColor("#C2410C");
    t.mdInlineCodeBg = QColor("#FDF3EA");
    return t;
}

Theme buildInk()
{
    Theme t;
    t.id = QStringLiteral("ink");
    t.name = QStringLiteral("青墨·墨夜");
    t.dark = true;
    t.windowBg = QColor("#0F1115");
    t.panelBg = QColor("#16181D");
    t.sidebarBg = QColor("#121419");
    t.editorBg = QColor("#0E1014");
    t.previewBg = QColor("#0E1014");
    t.border = QColor("#252A32");
    t.text = QColor("#E6E9ED");
    t.muted = QColor("#8B93A1");
    t.accent = QColor("#5BC0DA");
    t.hover = QColor("#1E222A");
    t.selection = QColor("#24313B");
    t.editorText = QColor("#DDE2E8");
    t.editorSelection = QColor("#2B4A5A");
    t.lineNumberBg = QColor("#0C0E11");
    t.lineNumberText = QColor("#4F5763");
    t.lineNumberCurrent = QColor("#5BC0DA");
    t.currentLine = QColor("#161A20");
    t.previewText = QColor("#DDE2E8");
    t.previewMuted = QColor("#8B93A1");
    t.previewCodeBg = QColor("#171A20");
    t.previewBorder = QColor("#282D36");
    t.previewQuote = QColor("#5BC0DA");
    t.previewHeading = QColor("#F1F5F9");
    t.mdHeading = QColor("#7DD3FC");
    t.mdCode = QColor("#8FD6B4");
    t.mdCodeBg = QColor("#171B21");
    t.mdQuote = QColor("#8B93A1");
    t.mdListMarker = QColor("#5BC0DA");
    t.mdLink = QColor("#7CB7FF");
    t.mdEmphasis = QColor("#C4B5FD");
    t.mdInlineCode = QColor("#F2A97E");
    t.mdInlineCodeBg = QColor("#20242B");
    return t;
}

Theme buildGithub()
{
    Theme t;
    t.id = QStringLiteral("github");
    t.name = QStringLiteral("清晓");
    t.dark = false;
    t.windowBg = QColor("#F3F5F8");
    t.panelBg = QColor("#FFFFFF");
    t.sidebarBg = QColor("#F6F8FA");
    t.editorBg = QColor("#FFFFFF");
    t.previewBg = QColor("#FFFFFF");
    t.border = QColor("#D0D7DE");
    t.text = QColor("#1F2328");
    t.muted = QColor("#676F79");
    t.accent = QColor("#085DC2");
    t.hover = QColor("#EAEEF2");
    t.selection = QColor("#B6E3FF");
    t.editorText = QColor("#1F2328");
    t.editorSelection = QColor("#B6E3FF");
    t.lineNumberBg = QColor("#F6F8FA");
    t.lineNumberText = QColor("#8C959F");
    t.lineNumberCurrent = QColor("#085DC2");
    t.currentLine = QColor("#F6F8FA");
    t.previewText = QColor("#1F2328");
    t.previewMuted = QColor("#656D76");
    t.previewCodeBg = QColor("#F6F8FA");
    t.previewBorder = QColor("#D0D7DE");
    t.previewQuote = QColor("#085DC2");
    t.previewHeading = QColor("#1F2328");
    t.mdHeading = QColor("#0550AE");
    t.mdCode = QColor("#116329");
    t.mdCodeBg = QColor("#F6F8FA");
    t.mdQuote = QColor("#656D76");
    t.mdListMarker = QColor("#085DC2");
    t.mdLink = QColor("#085DC2");
    t.mdEmphasis = QColor("#8250DF");
    t.mdInlineCode = QColor("#CF222E");
    t.mdInlineCodeBg = QColor("#F6F8FA");
    return t;
}

Theme buildSolarizedLight()
{
    Theme t;
    t.id = QStringLiteral("solarized");
    t.name = QStringLiteral("暖纸");
    t.dark = false;
    t.windowBg = QColor("#EEE8D5");
    t.panelBg = QColor("#FDF6E3");
    t.sidebarBg = QColor("#E7E0CC");
    t.editorBg = QColor("#FDF6E3");
    t.previewBg = QColor("#FDF6E3");
    t.border = QColor("#D9D0B8");
    t.text = QColor("#4C6067");
    t.muted = QColor("#566565");
    t.accent = QColor("#694E00");
    t.hover = QColor("#E6DFC8");
    t.selection = QColor("#E3D9BE");
    t.editorText = QColor("#4C6067");
    t.editorSelection = QColor("#E3D9BE");
    t.lineNumberBg = QColor("#F5EFDC");
    t.lineNumberText = QColor("#879696");
    t.lineNumberCurrent = QColor("#694E00");
    t.currentLine = QColor("#F5EFDC");
    t.previewText = QColor("#4C6067");
    t.previewMuted = QColor("#566565");
    t.previewCodeBg = QColor("#EEE8D5");
    t.previewBorder = QColor("#D9D0B8");
    t.previewQuote = QColor("#694E00");
    t.previewHeading = QColor("#073642");
    t.mdHeading = QColor("#073642");
    t.mdCode = QColor("#6B7C00");
    t.mdCodeBg = QColor("#EEE8D5");
    t.mdQuote = QColor("#566565");
    t.mdListMarker = QColor("#694E00");
    t.mdLink = QColor("#268BD2");
    t.mdEmphasis = QColor("#6C71C4");
    t.mdInlineCode = QColor("#CB4B16");
    t.mdInlineCodeBg = QColor("#EEE8D5");
    return t;
}

Theme buildLatte()
{
    Theme t;
    t.id = QStringLiteral("latte");
    t.name = QStringLiteral("拿铁");
    t.dark = false;
    t.windowBg = QColor("#E6E9EF");
    t.panelBg = QColor("#F8F9FC");
    t.sidebarBg = QColor("#EFF1F5");
    t.editorBg = QColor("#FFFFFF");
    t.previewBg = QColor("#FFFFFF");
    t.border = QColor("#CCD0DA");
    t.text = QColor("#4C4F69");
    t.muted = QColor("#636679");
    t.accent = QColor("#094CD2");
    t.hover = QColor("#DCE0E8");
    t.selection = QColor("#CCD0DA");
    t.editorText = QColor("#4C4F69");
    t.editorSelection = QColor("#BCC0CC");
    t.lineNumberBg = QColor("#F8F9FC");
    t.lineNumberText = QColor("#8C8FA1");
    t.lineNumberCurrent = QColor("#094CD2");
    t.currentLine = QColor("#F5F6FA");
    t.previewText = QColor("#4C4F69");
    t.previewMuted = QColor("#636679");
    t.previewCodeBg = QColor("#EFF1F5");
    t.previewBorder = QColor("#CCD0DA");
    t.previewQuote = QColor("#094CD2");
    t.previewHeading = QColor("#4C4F69");
    t.mdHeading = QColor("#8839EF");
    t.mdCode = QColor("#2E7D1F");
    t.mdCodeBg = QColor("#EFF1F5");
    t.mdQuote = QColor("#636679");
    t.mdListMarker = QColor("#094CD2");
    t.mdLink = QColor("#094CD2");
    t.mdEmphasis = QColor("#DF8E1D");
    t.mdInlineCode = QColor("#D20F39");
    t.mdInlineCodeBg = QColor("#EFF1F5");
    return t;
}

Theme buildTokyo()
{
    Theme t;
    t.id = QStringLiteral("tokyo");
    t.name = QStringLiteral("Tokyo Night");
    t.dark = true;
    t.windowBg = QColor("#16171F");
    t.panelBg = QColor("#1F2335");
    t.sidebarBg = QColor("#1A1C26");
    t.editorBg = QColor("#1A1B26");
    t.previewBg = QColor("#1A1B26");
    t.border = QColor("#292E42");
    t.text = QColor("#C0CAF5");
    t.muted = QColor("#858BAE");
    t.accent = QColor("#7AA2F7");
    t.hover = QColor("#292E42");
    t.selection = QColor("#33467C");
    t.editorText = QColor("#C0CAF5");
    t.editorSelection = QColor("#33467C");
    t.lineNumberBg = QColor("#16171F");
    t.lineNumberText = QColor("#3B4261");
    t.lineNumberCurrent = QColor("#7AA2F7");
    t.currentLine = QColor("#1F2335");
    t.previewText = QColor("#C0CAF5");
    t.previewMuted = QColor("#858BAE");
    t.previewCodeBg = QColor("#1F2335");
    t.previewBorder = QColor("#2F3549");
    t.previewQuote = QColor("#7AA2F7");
    t.previewHeading = QColor("#7AA2F7");
    t.mdHeading = QColor("#7AA2F7");
    t.mdCode = QColor("#9ECE6A");
    t.mdCodeBg = QColor("#1F2335");
    t.mdQuote = QColor("#858BAE");
    t.mdListMarker = QColor("#7AA2F7");
    t.mdLink = QColor("#7AA2F7");
    t.mdEmphasis = QColor("#BB9AF7");
    t.mdInlineCode = QColor("#FF9E64");
    t.mdInlineCodeBg = QColor("#24283B");
    return t;
}

Theme buildNord()
{
    Theme t;
    t.id = QStringLiteral("nord");
    t.name = QStringLiteral("北境");
    t.dark = true;
    t.windowBg = QColor("#242933");
    t.panelBg = QColor("#2E3440");
    t.sidebarBg = QColor("#2A303C");
    t.editorBg = QColor("#2E3440");
    t.previewBg = QColor("#2E3440");
    t.border = QColor("#3B4252");
    t.text = QColor("#ECEFF4");
    t.muted = QColor("#9AA4B8");
    t.accent = QColor("#88C0D0");
    t.hover = QColor("#3B4252");
    t.selection = QColor("#434C5E");
    t.editorText = QColor("#ECEFF4");
    t.editorSelection = QColor("#434C5E");
    t.lineNumberBg = QColor("#272C36");
    t.lineNumberText = QColor("#616E88");
    t.lineNumberCurrent = QColor("#88C0D0");
    t.currentLine = QColor("#343B48");
    t.previewText = QColor("#ECEFF4");
    t.previewMuted = QColor("#9AA4B8");
    t.previewCodeBg = QColor("#343B48");
    t.previewBorder = QColor("#434C5E");
    t.previewQuote = QColor("#88C0D0");
    t.previewHeading = QColor("#88C0D0");
    t.mdHeading = QColor("#88C0D0");
    t.mdCode = QColor("#A3BE8C");
    t.mdCodeBg = QColor("#343B48");
    t.mdQuote = QColor("#9AA4B8");
    t.mdListMarker = QColor("#88C0D0");
    t.mdLink = QColor("#81A1C1");
    t.mdEmphasis = QColor("#B48EAD");
    t.mdInlineCode = QColor("#D08770");
    t.mdInlineCodeBg = QColor("#3B4252");
    return t;
}

Theme buildDracula()
{
    Theme t;
    t.id = QStringLiteral("dracula");
    t.name = QStringLiteral("德古拉");
    t.dark = true;
    t.windowBg = QColor("#21222C");
    t.panelBg = QColor("#282A36");
    t.sidebarBg = QColor("#232530");
    t.editorBg = QColor("#282A36");
    t.previewBg = QColor("#282A36");
    t.border = QColor("#44475A");
    t.text = QColor("#F8F8F2");
    t.muted = QColor("#8A8FB5");
    t.accent = QColor("#C098F9");
    t.hover = QColor("#343746");
    t.selection = QColor("#44475A");
    t.editorText = QColor("#F8F8F2");
    t.editorSelection = QColor("#44475A");
    t.lineNumberBg = QColor("#21222C");
    t.lineNumberText = QColor("#6272A4");
    t.lineNumberCurrent = QColor("#C098F9");
    t.currentLine = QColor("#2E303E");
    t.previewText = QColor("#F8F8F2");
    t.previewMuted = QColor("#8A8FB5");
    t.previewCodeBg = QColor("#343746");
    t.previewBorder = QColor("#44475A");
    t.previewQuote = QColor("#C098F9");
    t.previewHeading = QColor("#FF79C6");
    t.mdHeading = QColor("#FF79C6");
    t.mdCode = QColor("#50FA7B");
    t.mdCodeBg = QColor("#343746");
    t.mdQuote = QColor("#8A8FB5");
    t.mdListMarker = QColor("#C098F9");
    t.mdLink = QColor("#8BE9FD");
    t.mdEmphasis = QColor("#C098F9");
    t.mdInlineCode = QColor("#F1FA8C");
    t.mdInlineCodeBg = QColor("#383A4A");
    return t;
}

Theme buildSolarizedDark()
{
    Theme t;
    t.id = QStringLiteral("solarized-dark");
    t.name = QStringLiteral("暮色");
    t.dark = true;
    t.windowBg = QColor("#00242E");
    t.panelBg = QColor("#073642");
    t.sidebarBg = QColor("#042B35");
    t.editorBg = QColor("#002B36");
    t.previewBg = QColor("#002B36");
    t.border = QColor("#124650");
    t.text = QColor("#93A1A1");
    t.muted = QColor("#8C9DA3");
    t.accent = QColor("#7CBBE7");
    t.hover = QColor("#0A3D49");
    t.selection = QColor("#0F3D48");
    t.editorText = QColor("#93A1A1");
    t.editorSelection = QColor("#0F3D48");
    t.lineNumberBg = QColor("#00242E");
    t.lineNumberText = QColor("#7A8F96");
    t.lineNumberCurrent = QColor("#7CBBE7");
    t.currentLine = QColor("#073642");
    t.previewText = QColor("#93A1A1");
    t.previewMuted = QColor("#8C9DA3");
    t.previewCodeBg = QColor("#073642");
    t.previewBorder = QColor("#124650");
    t.previewQuote = QColor("#7CBBE7");
    t.previewHeading = QColor("#B58900");
    t.mdHeading = QColor("#B58900");
    t.mdCode = QColor("#859900");
    t.mdCodeBg = QColor("#073642");
    t.mdQuote = QColor("#8C9DA3");
    t.mdListMarker = QColor("#7CBBE7");
    t.mdLink = QColor("#2AA198");
    t.mdEmphasis = QColor("#D33682");
    t.mdInlineCode = QColor("#CB4B16");
    t.mdInlineCodeBg = QColor("#073642");
    return t;
}

Theme makeLightTheme(const QString& id, const QString& name,
                      const QColor& windowBg, const QColor& panelBg, const QColor& editorBg,
                      const QColor& text, const QColor& muted, const QColor& accent,
                      const QColor& border, const QColor& hover, const QColor& selection,
                      const QColor& codeBg, const QColor& heading, bool centeredH1)
{
    Theme t;
    t.id = id;
    t.name = name;
    t.dark = false;
    t.centeredH1 = centeredH1;
    t.windowBg = windowBg;
    t.panelBg = panelBg;
    t.sidebarBg = panelBg;
    t.editorBg = editorBg;
    t.previewBg = editorBg;
    t.border = border;
    t.text = text;
    t.muted = muted;
    t.accent = accent;
    t.hover = hover;
    t.selection = selection;
    t.editorText = text;
    t.editorSelection = selection.darker(112);
    t.lineNumberBg = editorBg;
    t.lineNumberText = muted.lighter(135);
    t.lineNumberCurrent = accent;
    t.currentLine = selection.lighter(107);
    t.previewText = text;
    t.previewMuted = muted;
    t.previewCodeBg = codeBg;
    t.previewBorder = border;
    t.previewQuote = accent;
    t.previewHeading = heading;
    t.mdHeading = heading;
    t.mdCode = accent.darker(120);
    t.mdCodeBg = codeBg;
    t.mdQuote = muted;
    t.mdListMarker = accent;
    t.mdLink = accent;
    t.mdEmphasis = heading;
    t.mdInlineCode = accent.darker(125);
    t.mdInlineCodeBg = codeBg;
    return t;
}

Theme makeDarkTheme(const QString& id, const QString& name,
                    const QColor& windowBg, const QColor& panelBg, const QColor& editorBg,
                    const QColor& text, const QColor& muted, const QColor& accent,
                    const QColor& border, const QColor& hover, const QColor& selection,
                    const QColor& codeBg, const QColor& heading, bool centeredH1)
{
    Theme t;
    t.id = id;
    t.name = name;
    t.dark = true;
    t.centeredH1 = centeredH1;
    t.windowBg = windowBg;
    t.panelBg = panelBg;
    t.sidebarBg = windowBg;
    t.editorBg = editorBg;
    t.previewBg = editorBg;
    t.border = border;
    t.text = text;
    t.muted = muted;
    t.accent = accent;
    t.hover = hover;
    t.selection = selection;
    t.editorText = text;
    t.editorSelection = selection.lighter(112);
    t.lineNumberBg = editorBg;
    t.lineNumberText = muted.darker(115);
    t.lineNumberCurrent = accent;
    t.currentLine = hover;
    t.previewText = text;
    t.previewMuted = muted;
    t.previewCodeBg = codeBg;
    t.previewBorder = border;
    t.previewQuote = accent;
    t.previewHeading = heading;
    t.mdHeading = heading;
    t.mdCode = accent.lighter(115);
    t.mdCodeBg = codeBg;
    t.mdQuote = muted;
    t.mdListMarker = accent;
    t.mdLink = accent.lighter(110);
    t.mdEmphasis = heading;
    t.mdInlineCode = accent.lighter(115);
    t.mdInlineCodeBg = codeBg;
    return t;
}

Theme buildNewsprint()
{
    return makeLightTheme(
        QStringLiteral("newsprint"), QStringLiteral("报刊"),
        QColor("#ECE8DE"), QColor("#F4F1E8"), QColor("#FAF7EF"),
        QColor("#2B2925"), QColor("#6C6559"), QColor("#904028"),
        QColor("#D9D2C3"), QColor("#EAE4D8"), QColor("#E6DCCB"),
        QColor("#EFEADD"), QColor("#1F1D1A"), true);
}

Theme buildPixyll()
{
    return makeLightTheme(
        QStringLiteral("pixyll"), QStringLiteral("Pixyll"),
        QColor("#F5F7FA"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor("#33383E"), QColor("#666F7B"), QColor("#1C63AB"),
        QColor("#E3E8EE"), QColor("#EEF3F8"), QColor("#DCEBFA"),
        QColor("#F4F7FA"), QColor("#1F2933"), false);
}

Theme buildWhitey()
{
    return makeLightTheme(
        QStringLiteral("whitey"), QStringLiteral("素白"),
        QColor("#F6F7F9"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor("#2D333B"), QColor("#69717B"), QColor("#1F6A74"),
        QColor("#E4E8EC"), QColor("#EFF3F5"), QColor("#D8ECEF"),
        QColor("#F5F7F9"), QColor("#161B22"), true);
}

Theme buildNight()
{
    return makeDarkTheme(
        QStringLiteral("night"), QStringLiteral("夜幕"),
        QColor("#0E1520"), QColor("#131C2B"), QColor("#111A26"),
        QColor("#D6E0EE"), QColor("#8193AA"), QColor("#4EA1E8"),
        QColor("#223247"), QColor("#1A2637"), QColor("#234266"),
        QColor("#162233"), QColor("#EAF1FA"), false);
}

Theme buildGothic()
{
    return makeDarkTheme(
        QStringLiteral("gothic"), QStringLiteral("哥特暗红"),
        QColor("#141216"), QColor("#1A171D"), QColor("#17151A"),
        QColor("#E5DFE6"), QColor("#9C93A3"), QColor("#CD7A85"),
        QColor("#302B37"), QColor("#241F2A"), QColor("#4A2C38"),
        QColor("#1F1B24"), QColor("#F2E9EC"), false);
}

Theme buildVue()
{
    return makeDarkTheme(
        QStringLiteral("vue"), QStringLiteral("Vue 森夜"),
        QColor("#171B22"), QColor("#1E232C"), QColor("#1D222B"),
        QColor("#D5DAE2"), QColor("#8A93A1"), QColor("#42B883"),
        QColor("#303845"), QColor("#27303B"), QColor("#214A3C"),
        QColor("#232A33"), QColor("#E6EBF1"), false);
}

Theme buildNotionLight()
{
    Theme t = makeLightTheme(
        QStringLiteral("notion"), QStringLiteral("Notion"),
        QColor("#F7F6F3"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor("#37352F"), QColor("#706F6C"), QColor("#176888"),
        QColor("#E9E9E7"), QColor("#E8E7E4"), QColor("#C0E5F4"),
        QColor("#F7F6F3"), QColor("#37352F"), false);
    t.sidebarBg = QColor("#F7F6F3");
    t.lineNumberBg = QColor("#FFFFFF");
    t.lineNumberText = QColor("#B8B7B2");
    t.currentLine = QColor("#F7F6F3");
    t.previewBorder = QColor("#E9E9E7");
    t.previewQuote = QColor("#37352F");
    t.mdCode = QColor("#EC5757");
    t.mdCodeBg = QColor("#F7F6F3");
    t.mdInlineCode = QColor("#EC5757");
    t.mdInlineCodeBg = QColor("#F7F6F3");
    t.mdLink = QColor("#37352F");
    t.mdEmphasis = QColor("#37352F");
    t.mdListMarker = QColor("#37352F");
    t.linkColor = QColor("#37352F");
    t.linkUnderlineColor = QColor("#37352F");
    t.codeBlockRadius = 4;
    t.h1Scale = 2.2;
    t.h2Scale = 1.75;
    t.h3Scale = 1.4;
    t.h4Scale = 1.2;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    t.codeScale = 0.975;
    t.codeBlockScale = 0.975;
    t.previewCodeBlockText = QColor("#EC5757");
    t.hrColor = QColor("#38352F");
    t.hrThickness = 2;
    t.hrMarginTop = 10;
    t.hrMarginBottom = 10;
    t.quoteBarColor = QColor("#37352F");
    t.quotePanelBg = QColor("#FFFFFF");
    t.quoteTextColor = QColor("#37352F");
    t.quoteBarWidth = 4;
    t.quotePadTop = 10;
    t.quotePadBottom = 7;
    t.quotePadLeft = 22;
    t.quotePadRight = 14;
    t.quoteMarginTop = 10;
    t.quoteMarginBottom = 10;
    const QString sans = pickFamily({QStringLiteral("Segoe UI"), QStringLiteral("Helvetica Neue"),
                                     QStringLiteral("Helvetica"), QStringLiteral("Noto Sans CJK SC"),
                                     QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei"),
                                     QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")});
    const QString mono = pickFamily({QStringLiteral("SF Mono Medium"), QStringLiteral("SF Mono"),
                                     QStringLiteral("Fira Code"), QStringLiteral("Cousine"),
                                     QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"),
                                     QStringLiteral("Noto Sans Mono CJK SC")});
    QString css = QStringLiteral(R"CSS(
body { font-family: %sans%; line-height: 160%; }
p { margin-top: 8px; margin-bottom: 8px; line-height: 160%; }
h1, h2, h3, h4, h5, h6 { color: #37352f; font-weight: 700; }
h1 { margin-top: 22px; margin-bottom: 12px; line-height: 130%; }
h2 { margin-top: 20px; margin-bottom: 10px; line-height: 122%; }
h3 { margin-top: 18px; margin-bottom: 8px; line-height: 143%; }
h4 { margin-top: 16px; margin-bottom: 8px; line-height: 140%; }
a { color: #37352f; text-decoration: underline; }
code { color: #ec5757; background-color: #f7f6f3; font-family: %mono%; }
pre { color: #ec5757; background-color: #f7f6f3; font-family: %mono%; }
th { color: #37352f; background-color: #ffffff; border: 1px solid #e9e9e7; font-weight: 700; padding: 6px 13px; }
td { border: 1px solid #e9e9e7; padding: 6px 13px; }
)CSS");
    css.replace(QStringLiteral("%sans%"), cssFamily(sans));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildNotionDark()
{
    Theme t = makeDarkTheme(
        QStringLiteral("notion-dark"), QStringLiteral("Notion 暗色"),
        QColor("#2F3437"), QColor("#3F4447"), QColor("#2F3437"),
        QColor("#EBEBEB"), QColor("#B1B2B3"), QColor("#A0D8EF"),
        QColor("#4B5053"), QColor("#4B5053"), QColor("#2E5767"),
        QColor("#3F4447"), QColor("#EBEBEB"), false);
    t.sidebarBg = QColor("#3F4447");
    t.lineNumberBg = QColor("#2F3437");
    t.lineNumberText = QColor("#767A7B");
    t.currentLine = QColor("#353A3D");
    t.previewBorder = QColor("#4B5053");
    t.previewQuote = QColor("#EBEBEB");
    t.mdCode = QColor("#EC5757");
    t.mdCodeBg = QColor("#3F4447");
    t.mdInlineCode = QColor("#EC5757");
    t.mdInlineCodeBg = QColor("#3F4447");
    t.mdLink = QColor("#EBEBEB");
    t.mdEmphasis = QColor("#EBEBEB");
    t.mdListMarker = QColor("#EBEBEB");
    t.linkColor = QColor("#EBEBEB");
    t.linkUnderlineColor = QColor("#EBEBEB");
    t.codeBlockRadius = 4;
    t.h1Scale = 2.2;
    t.h2Scale = 1.75;
    t.h3Scale = 1.4;
    t.h4Scale = 1.2;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    t.codeScale = 0.975;
    t.codeBlockScale = 0.975;
    t.previewCodeBlockText = QColor("#EC5757");
    t.hrColor = QColor("#EBEBEB");
    t.hrThickness = 2;
    t.hrMarginTop = 10;
    t.hrMarginBottom = 10;
    t.quoteBarColor = QColor("#EBEBEB");
    t.quotePanelBg = QColor("#2F3437");
    t.quoteTextColor = QColor("#EBEBEB");
    t.quoteBarWidth = 4;
    t.quotePadTop = 10;
    t.quotePadBottom = 7;
    t.quotePadLeft = 22;
    t.quotePadRight = 14;
    t.quoteMarginTop = 10;
    t.quoteMarginBottom = 10;
    const QString sans = pickFamily({QStringLiteral("Segoe UI"), QStringLiteral("Helvetica Neue"),
                                     QStringLiteral("Helvetica"), QStringLiteral("Noto Sans CJK SC"),
                                     QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei"),
                                     QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")});
    const QString mono = pickFamily({QStringLiteral("SF Mono Medium"), QStringLiteral("SF Mono"),
                                     QStringLiteral("Fira Code"), QStringLiteral("Cousine"),
                                     QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"),
                                     QStringLiteral("Noto Sans Mono CJK SC")});
    QString css = QStringLiteral(R"CSS(
body { font-family: %sans%; color: #ebebeb; line-height: 160%; }
p { margin-top: 8px; margin-bottom: 8px; line-height: 160%; }
h1, h2, h3, h4, h5, h6 { color: #ebebeb; font-weight: 700; }
h1 { margin-top: 22px; margin-bottom: 12px; line-height: 130%; }
h2 { margin-top: 20px; margin-bottom: 10px; line-height: 122%; }
h3 { margin-top: 18px; margin-bottom: 8px; line-height: 143%; }
h4 { margin-top: 16px; margin-bottom: 8px; line-height: 140%; }
a { color: #ebebeb; text-decoration: underline; }
code { color: #ec5757; background-color: #3f4447; font-family: %mono%; }
pre { color: #ec5757; background-color: #3f4447; font-family: %mono%; }
th { color: #ebebeb; background-color: #2f3437; border: 1px solid #393c3f; font-weight: 700; padding: 6px 13px; }
td { border: 1px solid #393c3f; padding: 6px 13px; }
)CSS");
    css.replace(QStringLiteral("%sans%"), cssFamily(sans));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildLapisLight()
{
    Theme t = makeLightTheme(
        QStringLiteral("lapis"), QStringLiteral("Lapis"),
        QColor("#FFFFFF"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor("#40464F"), QColor("#697688"), QColor("#42679E"),
        QColor("#D9DFE4"), QColor("#F6F8FA"), QColor("#D9E4F2"),
        QColor("#F6F8FA"), QColor("#4870AC"), true);
    t.lineNumberBg = QColor("#FFFFFF");
    t.lineNumberText = QColor("#B4BDC9");
    t.currentLine = QColor("#F6F8FA");
    t.editorSelection = QColor("#CFE0F4");
    t.previewQuote = QColor("#40464F");
    t.previewBorder = QColor("#D9DFE4");
    t.mdCode = QColor("#4870AC");
    t.mdCodeBg = QColor("#F6F8FA");
    t.mdQuote = QColor("#6E7886");
    t.mdListMarker = QColor("#A2B6D4");
    t.mdEmphasis = QColor("#4870AC");
    t.mdInlineCode = QColor("#4870AC");
    t.mdInlineCodeBg = QColor("#F6F8FA");
    t.codeBlockRadius = 10;
    t.h1Scale = 1.82;
    t.h2Scale = 1.36;
    t.h3Scale = 1.27;
    t.h4Scale = 1.09;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    t.codeScale = 0.94;
    t.codeBlockScale = 0.94;
    t.previewCodeBlockText = QColor("#4F5467");
    t.justifyText = true;
    t.fullWidthTables = true;
    t.hrColor = QColor("#EEF2F5");
    t.hrThickness = 2;
    t.hrMarginTop = 20;
    t.hrMarginBottom = 20;
    t.quoteBarColor = QColor("#4870AC");
    t.quotePanelBg = QColor("#F6F8FA");
    t.quoteTextColor = QColor("#40464F");
    t.quoteBarWidth = 3;
    t.quotePadTop = 15;
    t.quotePadRight = 30;
    t.quotePadBottom = 15;
    t.quotePadLeft = 20;
    t.quoteMarginTop = 20;
    t.quoteMarginBottom = 20;
    t.quoteFontScale = 0.9;
    t.h2PillBg = QColor("#4870AC");
    t.h2PillFg = QColor("#FFFFFF");
    const QString sans = pickFamily({QStringLiteral("Cantarell"), QStringLiteral("Noto Sans CJK SC"),
                                     QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei"),
                                     QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")});
    const QString serif = pickFamily({QStringLiteral("SourceHanSerifCN"), QStringLiteral("Source Han Serif CN"),
                                      QStringLiteral("Source Han Serif SC"), QStringLiteral("Noto Serif CJK SC"),
                                      QStringLiteral("Noto Serif SC"), QStringLiteral("Songti SC"),
                                      QStringLiteral("SimSun"), QStringLiteral("Noto Serif CJK SC")});
    const QString mono = pickFamily({QStringLiteral("JetBrainsMono"), QStringLiteral("JetBrains Mono"),
                                     QStringLiteral("SF Mono"), QStringLiteral("DejaVu Sans Mono"),
                                     QStringLiteral("Noto Sans Mono CJK SC")});
    QString css = QStringLiteral(R"CSS(
body { font-family: %sans%; color: #40464f; }
p { margin-top: 6px; margin-bottom: 10px; line-height: 164%; }
h1, h2, h3, h4, h5, h6 { font-family: %serif%; color: #4870ac; }
h1 { font-weight: 700; margin-top: 12px; margin-bottom: 30px; }
h2 { color: #ffffff; font-weight: 700; margin-top: 7px; margin-bottom: 7px; }
h3 { font-weight: 700; margin-top: 15px; margin-bottom: 15px; }
h4 { font-weight: 400; margin-top: 12px; margin-bottom: 12px; }
h5 { font-weight: 400; margin-top: 9px; margin-bottom: 9px; }
h6 { font-weight: 400; margin-top: 6px; margin-bottom: 6px; }
strong { color: #4870ac; }
a { color: #4870ac; text-decoration: underline; }
code { color: #4870ac; background-color: #f6f8fa; font-family: %mono%; }
pre { color: #4f5467; background-color: #f6f8fa; font-family: %mono%; }
th { color: #4870ac; background-color: #ffffff; border: 1px solid #d9dfe4; font-family: %serif%; padding: 5px 10px; text-align: center; }
td { border: 1px solid #d9dfe4; padding: 5px 10px; }
h2 code, h2 a, h2 strong { color: #ffffff; background-color: transparent; }
)CSS");
    css.replace(QStringLiteral("%sans%"), cssFamily(sans));
    css.replace(QStringLiteral("%serif%"), cssFamily(serif));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildLapisDark()
{
    Theme t = makeDarkTheme(
        QStringLiteral("lapis-dark"), QStringLiteral("Lapis 暗色"),
        QColor("#181C24"), QColor("#1E222A"), QColor("#1E222A"),
        QColor("#E4E4E4"), QColor("#8F99AA"), QColor("#8F9EB5"),
        QColor("#3A4150"), QColor("#2A2F3B"), QColor("#344B63"),
        QColor("#080E1D"), QColor("#8393AD"), true);
    t.sidebarBg = QColor("#181C24");
    t.lineNumberBg = QColor("#1E222A");
    t.lineNumberText = QColor("#5E6878");
    t.currentLine = QColor("#242A35");
    t.editorSelection = QColor("#3A4F6B");
    t.previewBorder = QColor("#3A4150");
    t.previewQuote = QColor("#E4E4E4");
    t.mdCode = QColor("#ABBADA");
    t.mdCodeBg = QColor("#080E1D");
    t.mdQuote = QColor("#8F99AA");
    t.mdListMarker = QColor("#7D8A9F");
    t.mdEmphasis = QColor("#8393AD");
    t.mdInlineCode = QColor("#ABBADA");
    t.mdInlineCodeBg = QColor("#080E1D");
    t.codeBlockRadius = 10;
    t.h1Scale = 1.82;
    t.h2Scale = 1.36;
    t.h3Scale = 1.27;
    t.h4Scale = 1.09;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    t.codeScale = 0.94;
    t.codeBlockScale = 0.94;
    t.previewCodeBlockText = QColor("#ABBAD4");
    t.justifyText = true;
    t.fullWidthTables = true;
    t.hrColor = QColor("#47556D");
    t.hrThickness = 1;
    t.hrMarginTop = 20;
    t.hrMarginBottom = 20;
    t.quoteBarColor = QColor("#8393AD");
    t.quotePanelBg = QColor("#2A2F3B");
    t.quoteTextColor = QColor("#E4E4E4");
    t.quoteBarWidth = 3;
    t.quotePadTop = 15;
    t.quotePadRight = 30;
    t.quotePadBottom = 15;
    t.quotePadLeft = 20;
    t.quoteMarginTop = 20;
    t.quoteMarginBottom = 20;
    t.quoteFontScale = 0.9;
    t.h2PillBg = QColor("#47556D");
    t.h2PillFg = QColor("#E4E4E4");
    const QString sans = pickFamily({QStringLiteral("Cantarell"), QStringLiteral("Noto Sans CJK SC"),
                                     QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei"),
                                     QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")});
    const QString serif = pickFamily({QStringLiteral("SourceHanSerifCN"), QStringLiteral("Source Han Serif CN"),
                                      QStringLiteral("Source Han Serif SC"), QStringLiteral("Noto Serif CJK SC"),
                                      QStringLiteral("Noto Serif SC"), QStringLiteral("Songti SC"),
                                      QStringLiteral("SimSun"), QStringLiteral("Noto Serif CJK SC")});
    const QString mono = pickFamily({QStringLiteral("JetBrainsMono"), QStringLiteral("JetBrains Mono"),
                                     QStringLiteral("SF Mono"), QStringLiteral("DejaVu Sans Mono"),
                                     QStringLiteral("Noto Sans Mono CJK SC")});
    QString css = QStringLiteral(R"CSS(
body { font-family: %sans%; color: #e4e4e4; }
p { margin-top: 6px; margin-bottom: 10px; line-height: 164%; }
h1, h2, h3, h4, h5, h6 { font-family: %serif%; color: #8393ad; }
h1 { font-weight: 700; margin-top: 12px; margin-bottom: 30px; }
h2 { color: #e4e4e4; font-weight: 700; margin-top: 7px; margin-bottom: 7px; }
h3 { font-weight: 700; margin-top: 15px; margin-bottom: 15px; }
h4 { font-weight: 400; margin-top: 12px; margin-bottom: 12px; }
h5 { font-weight: 400; margin-top: 9px; margin-bottom: 9px; }
h6 { font-weight: 400; margin-top: 6px; margin-bottom: 6px; }
strong { color: #8393ad; }
a { color: #8393ad; text-decoration: underline; }
code { color: #abbad4; background-color: #080e1d; font-family: %mono%; }
pre { color: #abbad4; background-color: #080e1d; font-family: %mono%; }
th { color: #e4e4e4; background-color: #1e222a; border: 1px solid #47556d; font-family: %serif%; padding: 5px 10px; text-align: center; }
td { border: 1px solid #47556d; padding: 5px 10px; }
h2 code, h2 a, h2 strong { color: #e4e4e4; background-color: transparent; }
)CSS");
    css.replace(QStringLiteral("%sans%"), cssFamily(sans));
    css.replace(QStringLiteral("%serif%"), cssFamily(serif));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildGongwenLight()
{
    Theme t = makeLightTheme(
        QStringLiteral("gongwen"), QStringLiteral("公文"),
        QColor("#F2F1EE"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor("#111111"), QColor("#6D6B65"), QColor("#B50000"),
        QColor("#D9D6D0"), QColor("#EBE8E2"), QColor("#F3D6D6"),
        QColor("#F6F5F2"), QColor("#111111"), true);
    t.sidebarBg = QColor("#F2F1EE");
    t.lineNumberBg = QColor("#FFFFFF");
    t.lineNumberText = QColor("#B5B1A9");
    t.currentLine = QColor("#FAF9F6");
    t.editorSelection = QColor("#F1D2D2");
    t.previewQuote = QColor("#3D3D3D");
    t.previewHeading = QColor("#111111");
    t.mdCode = QColor("#3D3D3D");
    t.mdCodeBg = QColor("#F6F5F2");
    t.mdQuote = QColor("#6D6B65");
    t.mdListMarker = QColor("#3D3D3D");
    t.mdLink = QColor("#111111");
    t.mdEmphasis = QColor("#111111");
    t.mdInlineCode = QColor("#111111");
    t.mdInlineCodeBg = QColor("#F6F5F2");
    t.linkColor = QColor("#111111");
    t.linkUnderlineColor = QColor("#D40000");
    t.codeBlockBorderColor = QColor("#D9D6D0");
    t.codeBlockBorderWidth = 1;
    t.autoHeadingNumbers = true;
    t.paragraphIndentEm = 2.0;
    t.justifyText = true;
    t.fullWidthTables = true;
    t.previewMaxColumns = 28;
    t.h1Scale = 1.375;
    t.h2Scale = 1.0;
    t.h3Scale = 1.0;
    t.h4Scale = 1.0;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    t.codeScale = 0.78;
    t.codeBlockScale = 0.72;
    t.tableScale = 0.875;
    t.previewCodeBlockText = QColor("#111111");
    t.hrColor = QColor("#D40000");
    t.hrThickness = 2;
    t.hrMarginTop = 6;
    t.hrMarginBottom = 18;
    const QString fang = pickFamily({QStringLiteral("FangSong_GB2312"), QStringLiteral("仿宋_GB2312"),
                                     QStringLiteral("FangSong"), QStringLiteral("仿宋"),
                                     QStringLiteral("STFangsong"), QStringLiteral("华文仿宋"),
                                     QStringLiteral("Source Han Serif CN"), QStringLiteral("Noto Serif CJK SC"),
                                     QStringLiteral("Songti SC"), QStringLiteral("SimSun"),
                                     QStringLiteral("Noto Serif CJK SC")});
    const QString hei = pickFamily({QStringLiteral("Gongwen Hei"), QStringLiteral("STHeiti"),
                                    QStringLiteral("Source Han Sans SC"), QStringLiteral("Noto Sans SC"),
                                    QStringLiteral("Noto Sans CJK SC"), QStringLiteral("PingFang SC"),
                                    QStringLiteral("Microsoft YaHei"), QStringLiteral("SimHei"),
                                    QStringLiteral("Noto Sans CJK SC")});
    const QString kai = pickFamily({QStringLiteral("KaiTi_GB2312"), QStringLiteral("楷体_GB2312"),
                                    QStringLiteral("KaiTi"), QStringLiteral("楷体"),
                                    QStringLiteral("Kaiti SC"), QStringLiteral("STKaiti"),
                                    QStringLiteral("LXGW WenKai"), QStringLiteral("Noto Serif CJK SC"),
                                    QStringLiteral("SimSun"), QStringLiteral("Noto Serif CJK SC")});
    const QString xbs = pickFamily({QStringLiteral("Gongwen XiaoBiaoSong"), QStringLiteral("Source Han Serif SC"),
                                    QStringLiteral("Source Han Serif CN"), QStringLiteral("Noto Serif SC"),
                                    QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Songti SC"),
                                    QStringLiteral("STZhongsong"), QStringLiteral("SimSun"),
                                    QStringLiteral("Noto Serif CJK SC")});
    const QString mono = pickFamily({QStringLiteral("JetBrains Mono"), QStringLiteral("SF Mono"),
                                     QStringLiteral("Menlo"), QStringLiteral("Consolas"),
                                     QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Noto Sans Mono CJK SC")});
    t.quoteBarColor = QColor("#C9C5BD");
    t.quotePanelBg = QColor("#FFFFFF");
    t.quoteTextColor = QColor("#3D3D3D");
    t.quoteFontFamily = kai;
    t.quoteBarWidth = 3;
    t.quotePadTop = 2;
    t.quotePadRight = 2;
    t.quotePadBottom = 2;
    t.quotePadLeft = 18;
    t.quoteMarginTop = 6;
    t.quoteMarginBottom = 6;
    QString css = QStringLiteral(R"CSS(
body { font-family: %fang%; color: #111111; line-height: 181%; }
p { margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h1 { font-family: %xbs%; color: #111111; font-weight: 900; margin-top: 8px; margin-bottom: 30px; line-height: 150%; }
h2 { font-family: %hei%; color: #111111; font-weight: 400; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h3 { font-family: %kai%; color: #111111; font-weight: 400; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h4 { font-family: %fang%; color: #111111; font-weight: 700; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h5, h6 { font-family: %fang%; color: #111111; font-weight: 400; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
strong { font-weight: bold; }
em { font-family: %kai%; font-style: normal; }
a { color: #111111; text-decoration: underline; }
code { color: #111111; background-color: #f6f5f2; border: 1px solid #d9d6d0; font-family: %mono%; }
pre { color: #111111; background-color: #f6f5f2; border: 1px solid #d9d6d0; font-family: %mono%; }
th { color: #111111; background-color: #ffffff; border: 1px solid #111111; font-family: %hei%; font-weight: 400; text-align: center; padding: 4px 9px; }
td { border: 1px solid #111111; padding: 4px 9px; }
)CSS");
    css.replace(QStringLiteral("%fang%"), cssFamily(fang));
    css.replace(QStringLiteral("%hei%"), cssFamily(hei));
    css.replace(QStringLiteral("%kai%"), cssFamily(kai));
    css.replace(QStringLiteral("%xbs%"), cssFamily(xbs));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildGongwenDark()
{
    Theme t = makeDarkTheme(
        QStringLiteral("gongwen-dark"), QStringLiteral("公文·暗色"),
        QColor("#171614"), QColor("#1D1C1A"), QColor("#1D1C1A"),
        QColor("#DDD8CE"), QColor("#8A8479"), QColor("#E97268"),
        QColor("#3A3834"), QColor("#24231F"), QColor("#4F322E"),
        QColor("#252421"), QColor("#DDD8CE"), true);
    t.sidebarBg = QColor("#171614");
    t.lineNumberBg = QColor("#1D1C1A");
    t.lineNumberText = QColor("#5F5A52");
    t.currentLine = QColor("#24231F");
    t.editorSelection = QColor("#4F322E");
    t.previewQuote = QColor("#B9B3A7");
    t.previewHeading = QColor("#DDD8CE");
    t.previewBorder = QColor("#3A3834");
    t.mdCode = QColor("#D6C7B0");
    t.mdCodeBg = QColor("#252421");
    t.mdQuote = QColor("#8A8479");
    t.mdListMarker = QColor("#B9B3A7");
    t.mdLink = QColor("#DDD8CE");
    t.mdEmphasis = QColor("#DDD8CE");
    t.mdInlineCode = QColor("#D6C7B0");
    t.mdInlineCodeBg = QColor("#252421");
    t.linkColor = QColor("#DDD8CE");
    t.linkUnderlineColor = QColor("#E5594D");
    t.codeBlockBorderColor = QColor("#3A3834");
    t.codeBlockBorderWidth = 1;
    t.autoHeadingNumbers = true;
    t.paragraphIndentEm = 2.0;
    t.justifyText = true;
    t.fullWidthTables = true;
    t.previewMaxColumns = 28;
    t.h1Scale = 1.375;
    t.h2Scale = 1.0;
    t.h3Scale = 1.0;
    t.h4Scale = 1.0;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    t.codeScale = 0.78;
    t.codeBlockScale = 0.72;
    t.tableScale = 0.875;
    t.previewCodeBlockText = QColor("#DDD8CE");
    t.hrColor = QColor("#E5594D");
    t.hrThickness = 2;
    t.hrMarginTop = 6;
    t.hrMarginBottom = 18;
    const QString fang = pickFamily({QStringLiteral("FangSong_GB2312"), QStringLiteral("仿宋_GB2312"),
                                     QStringLiteral("FangSong"), QStringLiteral("仿宋"),
                                     QStringLiteral("STFangsong"), QStringLiteral("华文仿宋"),
                                     QStringLiteral("Source Han Serif CN"), QStringLiteral("Noto Serif CJK SC"),
                                     QStringLiteral("Songti SC"), QStringLiteral("SimSun"),
                                     QStringLiteral("Noto Serif CJK SC")});
    const QString hei = pickFamily({QStringLiteral("Gongwen Hei"), QStringLiteral("STHeiti"),
                                    QStringLiteral("Source Han Sans SC"), QStringLiteral("Noto Sans SC"),
                                    QStringLiteral("Noto Sans CJK SC"), QStringLiteral("PingFang SC"),
                                    QStringLiteral("Microsoft YaHei"), QStringLiteral("SimHei"),
                                    QStringLiteral("Noto Sans CJK SC")});
    const QString kai = pickFamily({QStringLiteral("KaiTi_GB2312"), QStringLiteral("楷体_GB2312"),
                                    QStringLiteral("KaiTi"), QStringLiteral("楷体"),
                                    QStringLiteral("Kaiti SC"), QStringLiteral("STKaiti"),
                                    QStringLiteral("LXGW WenKai"), QStringLiteral("Noto Serif CJK SC"),
                                    QStringLiteral("SimSun"), QStringLiteral("Noto Serif CJK SC")});
    const QString xbs = pickFamily({QStringLiteral("Gongwen XiaoBiaoSong"), QStringLiteral("Source Han Serif SC"),
                                    QStringLiteral("Source Han Serif CN"), QStringLiteral("Noto Serif SC"),
                                    QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Songti SC"),
                                    QStringLiteral("STZhongsong"), QStringLiteral("SimSun"),
                                    QStringLiteral("Noto Serif CJK SC")});
    const QString mono = pickFamily({QStringLiteral("JetBrains Mono"), QStringLiteral("SF Mono"),
                                     QStringLiteral("Menlo"), QStringLiteral("Consolas"),
                                     QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Noto Sans Mono CJK SC")});
    t.quoteBarColor = QColor("#4A4741");
    t.quotePanelBg = QColor("#1D1C1A");
    t.quoteTextColor = QColor("#B9B3A7");
    t.quoteFontFamily = kai;
    t.quoteBarWidth = 3;
    t.quotePadTop = 2;
    t.quotePadRight = 2;
    t.quotePadBottom = 2;
    t.quotePadLeft = 18;
    t.quoteMarginTop = 6;
    t.quoteMarginBottom = 6;
    QString css = QStringLiteral(R"CSS(
body { font-family: %fang%; color: #ddd8ce; line-height: 181%; }
p { margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h1 { font-family: %xbs%; color: #ddd8ce; font-weight: 900; margin-top: 8px; margin-bottom: 30px; line-height: 150%; }
h2 { font-family: %hei%; color: #ddd8ce; font-weight: 400; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h3 { font-family: %kai%; color: #ddd8ce; font-weight: 400; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h4 { font-family: %fang%; color: #ddd8ce; font-weight: 700; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
h5, h6 { font-family: %fang%; color: #ddd8ce; font-weight: 400; margin-top: 0px; margin-bottom: 0px; line-height: 181%; }
strong { font-weight: bold; }
em { font-family: %kai%; font-style: normal; }
a { color: #ddd8ce; text-decoration: underline; }
code { color: #ddd8ce; background-color: #252421; border: 1px solid #3a3834; font-family: %mono%; }
pre { color: #ddd8ce; background-color: #252421; border: 1px solid #3a3834; font-family: %mono%; }
th { color: #ddd8ce; background-color: #1d1c1a; border: 1px solid #8a847a; font-family: %hei%; font-weight: 400; text-align: center; padding: 4px 9px; }
td { border: 1px solid #8a847a; padding: 4px 9px; }
)CSS");
    css.replace(QStringLiteral("%fang%"), cssFamily(fang));
    css.replace(QStringLiteral("%hei%"), cssFamily(hei));
    css.replace(QStringLiteral("%kai%"), cssFamily(kai));
    css.replace(QStringLiteral("%xbs%"), cssFamily(xbs));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildPurple()
{
    Theme t = makeLightTheme(
        QStringLiteral("purple"), QStringLiteral("Purple"),
        QColor("#FAFAFA"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor("#444444"), QColor("#717171"), QColor("#73579D"),
        QColor("#E7E7E7"), QColor("#EEEEEE"), QColor("#E6DFF3"),
        QColor("#F4F2F9"), QColor("#8064A9"), true);
    t.sidebarBg = QColor("#FAFAFA");
    t.previewCodeBg = QColor("#FDFDFD");
    t.previewBorder = QColor("#E7E7E7");
    t.previewQuote = QColor("#444444");
    t.lineNumberBg = QColor("#FFFFFF");
    t.lineNumberText = QColor("#B8B8B8");
    t.currentLine = QColor("#FAF8FD");
    t.editorSelection = QColor("#DCD2EE");
    t.mdHeading = QColor("#8064A9");
    t.mdCode = QColor("#3A3432");
    t.mdCodeBg = QColor("#FDFDFD");
    t.previewCodeBlockText = QColor("#3A3432");
    t.mdQuote = QColor("#717171");
    t.mdListMarker = QColor("#8064A9");
    t.mdLink = QColor("#2AA899");
    t.mdEmphasis = QColor("#444444");
    t.mdInlineCode = QColor("#745FB5");
    t.mdInlineCodeBg = QColor("#F4F2F9");
    t.linkColor = QColor("#2AA899");
    t.linkUnderlineColor = QColor("#BBBBBB");
    t.codeBlockBorderColor = QColor("#E7E7E7");
    t.codeBlockBorderWidth = 1;
    t.codeBlockRadius = 5;
    t.h1UnderlineColor = QColor("#8064A9");
    t.h2BarColor = QColor("#8064A9");
    t.quoteBarColor = QColor("#E3DFF0");
    t.quotePanelBg = QColor("#F7F5FC");
    t.quoteTextColor = QColor("#444444");
    t.quoteBarWidth = 5;
    t.quotePadTop = 4;
    t.quotePadRight = 4;
    t.quotePadBottom = 4;
    t.quotePadLeft = 15;
    t.quoteMarginTop = 12;
    t.quoteMarginBottom = 12;
    t.hrColor = QColor("#E7E7E7");
    t.hrThickness = 1;
    t.hrMarginTop = 20;
    t.hrMarginBottom = 20;
    t.h1Scale = 2.0;
    t.h2Scale = 1.6;
    t.h3Scale = 1.4;
    t.h4Scale = 1.2;
    t.h5Scale = 1.0;
    t.h6Scale = 1.0;
    const QString sans = pickFamily({QStringLiteral("Open Sans"), QStringLiteral("Clear Sans"),
                                     QStringLiteral("Helvetica Neue"), QStringLiteral("Helvetica"),
                                     QStringLiteral("Arial"), QStringLiteral("Noto Sans CJK SC"),
                                     QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei"),
                                     QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC")});
    const QString title = pickFamily({QStringLiteral("EB Garamond"), QStringLiteral("Source Sans Pro"),
                                      QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Noto Serif SC"),
                                      QStringLiteral("Songti SC"), QStringLiteral("SimSun"),
                                      QStringLiteral("Liberation Serif")});
    const QString mono = pickFamily({QStringLiteral("Courier Prime"), QStringLiteral("Courier New"),
                                     QStringLiteral("Courier"), QStringLiteral("Liberation Mono"),
                                     QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Noto Sans Mono CJK SC")});
    QString css = QStringLiteral(R"CSS(
body { font-family: %sans%; color: #444444; line-height: 160%; }
p { margin-top: 6px; margin-bottom: 10px; line-height: 160%; }
h1, h2, h3, h4, h5, h6 { font-family: %title%; color: #8064a9; font-weight: 400; }
h1 { margin-top: 18px; margin-bottom: 2px; line-height: 150%; }
h2 { margin-top: 22px; margin-bottom: 2px; line-height: 130%; }
h3 { margin-top: 18px; margin-bottom: 8px; line-height: 130%; }
h4 { margin-top: 14px; margin-bottom: 6px; line-height: 130%; }
h5, h6 { margin-top: 10px; margin-bottom: 4px; line-height: 130%; }
a { color: #2aa899; text-decoration: underline; }
code { color: #745fb5; background-color: #f4f2f9; font-family: %mono%; }
pre { color: #3a3432; background-color: #fdfdfd; font-family: %mono%; }
th { color: #444444; background-color: #fcfcfc; border: 1px solid #dddddd; font-weight: 700; padding: 8px; }
td { border: 1px solid #dddddd; padding: 8px; }
)CSS");
    css.replace(QStringLiteral("%sans%"), cssFamily(sans));
    css.replace(QStringLiteral("%title%"), cssFamily(title));
    css.replace(QStringLiteral("%mono%"), cssFamily(mono));
    t.previewExtraCss = css;
    return t;
}


Theme buildTheme(const QString& id)
{
    static const QHash<QString, Theme (*)()> builders = {
        {QStringLiteral("simple"), &buildSimple},
        {QStringLiteral("notion"), &buildNotionLight},
        {QStringLiteral("notion-dark"), &buildNotionDark},
        {QStringLiteral("lapis"), &buildLapisLight},
        {QStringLiteral("lapis-dark"), &buildLapisDark},
        {QStringLiteral("gongwen"), &buildGongwenLight},
        {QStringLiteral("gongwen-dark"), &buildGongwenDark},
        {QStringLiteral("purple"), &buildPurple},
        {QStringLiteral("paper"), &buildPaper},
        {QStringLiteral("ink"), &buildInk},
        {QStringLiteral("github"), &buildGithub},
        {QStringLiteral("solarized"), &buildSolarizedLight},
        {QStringLiteral("latte"), &buildLatte},
        {QStringLiteral("tokyo"), &buildTokyo},
        {QStringLiteral("nord"), &buildNord},
        {QStringLiteral("dracula"), &buildDracula},
        {QStringLiteral("solarized-dark"), &buildSolarizedDark},
        {QStringLiteral("newsprint"), &buildNewsprint},
        {QStringLiteral("pixyll"), &buildPixyll},
        {QStringLiteral("whitey"), &buildWhitey},
        {QStringLiteral("night"), &buildNight},
        {QStringLiteral("gothic"), &buildGothic},
        {QStringLiteral("vue"), &buildVue},
    };
    const auto it = builders.constFind(id);
    if (it != builders.constEnd()) {
        return it.value()();
    }
    return buildSimple();
}

} // namespace

qreal contrastRatio(const QColor& foreground, const QColor& background)
{
    if (!foreground.isValid() || !background.isValid()) {
        return 1.0;
    }
    const QColor bg = background.toRgb();
    QColor fg = foreground.toRgb();
    if (fg.alpha() < 255) {
        fg = compositeOver(fg, bg);
    }
    const qreal left = relativeLuminance(fg);
    const qreal right = relativeLuminance(bg);
    const qreal lighter = qMax(left, right);
    const qreal darker = qMin(left, right);
    return (lighter + 0.05) / (darker + 0.05);
}

QColor ensureContrast(const QColor& foreground, const QColor& background, qreal minRatio)
{
    if (!background.isValid()) {
        return foreground.isValid() ? foreground.toRgb() : QColor(Qt::black);
    }
    const QColor bg = background.toRgb();
    QColor base = foreground.isValid() ? foreground.toRgb() : QColor(Qt::black);
    if (base.alpha() < 255) {
        base = compositeOver(base, bg);
    }
    base.setAlpha(255);

    const qreal targetRatio = qMax<qreal>(1.0, minRatio);
    if (contrastRatio(base, bg) >= targetRatio) {
        return base;
    }

    const QColor black(Qt::black);
    const QColor white(Qt::white);
    const QColor target = contrastRatio(black, bg) >= contrastRatio(white, bg) ? black : white;
    if (contrastRatio(target, bg) < targetRatio) {
        return target;
    }

    // 二分查找向黑/白混合的最小比例，尽量保留原色相。
    qreal low = 0.0;
    qreal high = 1.0;
    for (int i = 0; i < 20; ++i) {
        const qreal mid = (low + high) / 2.0;
        QColor candidate = mixColors(base, target, mid);
        candidate.setAlpha(255);
        if (contrastRatio(candidate, bg) >= targetRatio) {
            high = mid;
        } else {
            low = mid;
        }
    }
    QColor result = mixColors(base, target, high);
    result.setAlpha(255);
    return result;
}

QList<ThemeInfo> availableThemes()
{
    return {
        {QStringLiteral("simple"), QStringLiteral("简约"), QStringLiteral("纯白纸面 + 居中标题 + 蓝色链接"), false},
        {QStringLiteral("notion"), QStringLiteral("Notion"), QStringLiteral("复刻 Notion：暖白纸面、黑色文字与灰色代码块"), false},
        {QStringLiteral("lapis"), QStringLiteral("Lapis"), QStringLiteral("复刻 Lapis：蓝色点缀、衬线标题与蓝色胶囊二级标题"), false},
        {QStringLiteral("gongwen"), QStringLiteral("公文"), QStringLiteral("GB/T 9704 公文排版：仿宋正文、居中标题、自动序号与红色分隔线"), false},
        {QStringLiteral("purple"), QStringLiteral("Purple"), QStringLiteral("复刻 Purple：紫色衬线标题、短横线与左侧竖条二级标题"), false},
        {QStringLiteral("paper"), QStringLiteral("青墨·纸白"), QStringLiteral("素净白 + 青墨蓝绿强调色"), false},
        {QStringLiteral("github"), QStringLiteral("清晓"), QStringLiteral("清爽冷白，蓝色强调"), false},
        {QStringLiteral("solarized"), QStringLiteral("暖纸"), QStringLiteral("Solarized Light"), false},
        {QStringLiteral("latte"), QStringLiteral("拿铁"), QStringLiteral("柔和浅灰，多色语法"), false},
        {QStringLiteral("newsprint"), QStringLiteral("报刊"), QStringLiteral("暖纸底色 + 居中标题 + 砖红强调"), false},
        {QStringLiteral("pixyll"), QStringLiteral("Pixyll"), QStringLiteral("极简白 + 经典蓝链接"), false},
        {QStringLiteral("whitey"), QStringLiteral("素白"), QStringLiteral("纯白 + 青色强调 + 居中标题"), false},
        {QStringLiteral("ink"), QStringLiteral("青墨·墨夜"), QStringLiteral("深墨底 + 冰蓝强调色"), true},
        {QStringLiteral("notion-dark"), QStringLiteral("Notion 暗色"), QStringLiteral("复刻 Notion 暗色：深灰底 + Notion 蓝"), true},
        {QStringLiteral("lapis-dark"), QStringLiteral("Lapis 暗色"), QStringLiteral("复刻 Lapis 暗色：深蓝底 + 灰蓝强调"), true},
        {QStringLiteral("gongwen-dark"), QStringLiteral("公文·暗色"), QStringLiteral("GB/T 9704 公文排版暗色：暖墨底 + 公文红"), true},
        {QStringLiteral("tokyo"), QStringLiteral("Tokyo Night"), QStringLiteral("深蓝紫夜色"), true},
        {QStringLiteral("nord"), QStringLiteral("北境"), QStringLiteral("Nord 冷灰蓝"), true},
        {QStringLiteral("dracula"), QStringLiteral("德古拉"), QStringLiteral("Dracula 紫粉夜色"), true},
        {QStringLiteral("solarized-dark"), QStringLiteral("暮色"), QStringLiteral("Solarized Dark"), true},
        {QStringLiteral("night"), QStringLiteral("夜幕"), QStringLiteral("深海军蓝 + 天蓝强调"), true},
        {QStringLiteral("gothic"), QStringLiteral("哥特暗红"), QStringLiteral("炭黑底 + 暗红强调"), true},
        {QStringLiteral("vue"), QStringLiteral("Vue 森夜"), QStringLiteral("墨绿夜底 + Vue 绿强调"), true},
    };
}

QString defaultLightThemeId()
{
    return QStringLiteral("simple");
}

QString defaultDarkThemeId()
{
    return QStringLiteral("ink");
}

Theme makeThemeById(const QString& id)
{
    return buildTheme(id);
}

Theme makeTheme(ThemeKind kind)
{
    return buildTheme(kind == ThemeKind::Dark ? defaultDarkThemeId() : defaultLightThemeId());
}

QString Theme::appStyleSheet() const
{
    QString qss = QStringLiteral(R"QSS(
* { outline: 0; }
QMainWindow, QDialog { background: %windowBg%; }
QWidget { color: %text%; font-family: "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Microsoft YaHei", "PingFang SC", sans-serif; font-size: 10pt; }
QMenuBar { background: %windowBg%; color: %text%; padding: 4px 10px; border: none; }
QMenuBar::item { padding: 5px 10px; border-radius: 6px; background: transparent; }
QMenuBar::item:focus { background: %accentSoft%; color: %accent%; }
QMenuBar::item:selected { background: %hover%; }
QMenuBar::item:hover { background: %hover%; }
QWidget#TitleBar { background: %windowBg%; border-bottom: 1px solid %border%; }
QWidget#TitleBar QMenuBar { background: transparent; padding: 0; margin: 0; border: none; }
QWidget#TitleBar QMenuBar::item { padding: 6px 10px; }
QLabel#TitleLabel { color: %text%; font-size: 11pt; font-weight: bold; }
QMenu { background: %panelBg%; color: %text%; border: 1px solid %border%; padding: 6px; }
QMenu::item { padding: 6px 28px 6px 22px; border-radius: 5px; margin: 1px 2px; }
QMenu::item:selected { background: %accentSoft%; color: %accent%; }
QMenu::item:focus { background: %accentSoft%; color: %accent%; }
QMenu:focus { border: 1px solid %accent%; }
QMenu::item:disabled { color: %muted%; }
QMenu::separator { height: 1px; background: %border%; margin: 5px 10px; }
QToolBar { background: %windowBg%; border: none; border-bottom: 1px solid %border%; spacing: 2px; padding: 4px 8px; }
QToolButton { background: transparent; color: %text%; border: 1px solid transparent; border-radius: 7px; padding: 4px 6px; }
QToolButton:hover { background: %hover%; }
QToolButton:pressed { background: %selection%; }
QToolButton:checked { background: %accentSoft%; color: %accent%; border: 1px solid %accentBorder%; }
QToolButton:focus { background: %hover%; border: 2px solid %accent%; padding: 3px 5px; }
QToolButton:checked:focus { background: %accentSoft%; color: %accent%; border: 2px solid %accent%; padding: 3px 5px; }
QToolButton:disabled { color: %muted%; }
QToolBar:focus { border-bottom: 1px solid %accent%; }
QToolBar::separator { width: 1px; background: %border%; margin: 4px 5px; }
QSplitter::handle { background: %border%; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }
QTabWidget::pane { border: none; background: %editorBg%; }
QTabBar { background: transparent; }
QTabBar::tab { background: transparent; color: %muted%; padding: 8px 16px; margin: 6px 2px 0 2px; border: 1px solid transparent; border-bottom: none; border-top-left-radius: 8px; border-top-right-radius: 8px; min-width: 64px; }
QTabBar::tab:selected { background: %editorBg%; color: %text%; border-color: %border%; }
QTabBar::tab:hover:!selected { background: %hover%; color: %text%; }
QTabBar:focus { background: transparent; }
QTabBar::tab:focus { border: 1px solid %accent%; color: %text%; }
QTabBar::tab:selected:focus { border-color: %accent%; color: %text%; }
QTabBar::close-button { subcontrol-position: right; margin: 2px; }
QTabWidget#SidebarTabs::pane { border: none; background: %sidebarBg%; }
QTabWidget#SidebarTabs::tab-bar { left: 4px; }
QTabWidget#SidebarTabs QTabBar { background: transparent; }
QTabWidget#SidebarTabs QTabBar::tab { background: transparent; color: %muted%; padding: 5px 1px; margin: 4px 2px; border: none; border-radius: 7px; min-width: 0px; }
QTabWidget#SidebarTabs QTabBar::tab:selected { background: %accentSoft%; color: %accent%; border: 1px solid %accentBorder%; font-weight: bold; }
QTabWidget#SidebarTabs QTabBar::tab:hover:!selected { background: %hover%; color: %text%; }
QTabWidget#SidebarTabs QTabBar:focus { background: transparent; }
QTabWidget#SidebarTabs QTabBar::tab:focus { border: 1px solid %accent%; color: %text%; padding: 4px 0px; }
QTabWidget#SidebarTabs QTabBar::tab:selected:focus { border-color: %accent%; color: %accent%; padding: 5px 1px; }
QTreeView, QListView, QListWidget, QTreeWidget { background: %sidebarBg%; color: %text%; border: none; padding: 4px 6px; }
QTreeView:focus, QListView:focus, QListWidget:focus, QTreeWidget:focus { border: 2px solid %accent%; border-radius: 6px; padding: 2px 4px; }
QTableView:focus, QTableWidget:focus { border: 2px solid %accent%; border-radius: 6px; }
QTreeView::item, QListView::item, QListWidget::item, QTreeWidget::item { padding: 5px 4px; border-radius: 5px; }
QTreeView::item:hover, QListView::item:hover, QListWidget::item:hover, QTreeWidget::item:hover { background: %hover%; }
QTreeView::item:selected, QListView::item:selected, QListWidget::item:selected, QTreeWidget::item:selected { background: %selection%; color: %text%; }
QTreeView#FileTreeView::item:selected:!active { background: %hover%; color: %text%; }
QHeaderView { background: %panelBg%; border: none; }
QHeaderView::section { background: %sidebarBg%; color: %muted%; border: none; border-right: 1px solid %border%; border-bottom: 1px solid %border%; padding: 7px 6px; font-size: 9pt; font-weight: bold; }
QHeaderView::section:hover { background: %hover%; color: %text%; }
QPlainTextEdit { background-color: %editorBg%; color: %editorText%; border: none; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QPlainTextEdit:focus, QTextEdit:focus, QTextBrowser:focus { border: 1px solid %accent%; }
QTextBrowser { background-color: %previewBg%; color: %previewText%; border: none; selection-background-color: %previewCodeBg%; selection-color: %previewText%; }
QLineEdit { background: %editorBg%; color: %editorText%; border: 1px solid %border%; border-radius: 7px; padding: 5px 9px; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QLineEdit:focus { border: 2px solid %accent%; padding: 4px 8px; }
QLineEdit:disabled { background: %windowBg%; color: %muted%; }
QComboBox { background: %editorBg%; color: %editorText%; border: 1px solid %border%; border-radius: 7px; padding: 5px 9px; padding-right: 28px; min-height: 20px; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QComboBox:hover { border-color: %accentBorder%; }
QComboBox:focus, QComboBox:on { border: 2px solid %accent%; padding: 4px 8px; padding-right: 27px; }
QComboBox:disabled { background: %windowBg%; color: %muted%; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: top right; width: 24px; border: none; background: transparent; }
QComboBox::down-arrow { %comboArrow% width: 10px; height: 10px; }
QComboBox QAbstractItemView { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 6px; padding: 4px; outline: 0; selection-background-color: %selection%; selection-color: %text%; }
QComboBox QAbstractItemView:focus { border: 1px solid %accent%; }
QComboBox QAbstractItemView::item { padding: 5px 8px; border-radius: 4px; }
QComboBox QAbstractItemView::item:hover { background: %hover%; }
QComboBox QAbstractItemView::item:selected { background: %selection%; color: %text%; }
QPushButton { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 7px; padding: 5px 14px; }
QPushButton:hover { background: %hover%; }
QPushButton:pressed { background: %selection%; }
QPushButton:focus { border: 2px solid %accent%; padding: 4px 13px; }
QPushButton:disabled { background: %panelBg%; color: %muted%; border-color: %border%; }
QPushButton:default { background: %accent%; color: %accentText%; border-color: %accent%; }
QPushButton:default:hover { background: %accentHover%; border-color: %accentHover%; }
QPushButton:default:pressed { background: %accentPressed%; border-color: %accentPressed%; }
QPushButton:default:focus { border: 2px solid %text%; padding: 4px 13px; }
QCheckBox { spacing: 6px; color: %muted%; }
QCheckBox:focus { color: %text%; }
QCheckBox:disabled { color: %muted%; }
QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid %border%; border-radius: 4px; background: %editorBg%; }
QCheckBox::indicator:focus { width: 12px; height: 12px; border: 2px solid %accent%; }
QCheckBox::indicator:checked { background: %accent%; border-color: %accent%; %checkImage% }
QCheckBox::indicator:checked:focus { width: 12px; height: 12px; border: 2px solid %text%; %checkImage% }
QStatusBar { background: %windowBg%; color: %muted%; border-top: 1px solid %border%; }
QStatusBar::item { border: none; }
QStatusBar QLabel { color: %muted%; padding: 2px 9px; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: %scroll%; border-radius: 4px; min-height: 32px; }
QScrollBar::handle:vertical:hover { background: %scrollHover%; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: %scroll%; border-radius: 4px; min-width: 32px; }
QScrollBar::handle:horizontal:hover { background: %scrollHover%; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
QScrollBar:focus { background: %accentSoft%; border-radius: 5px; }
QScrollBar::handle:focus { background: %accent%; }
QScrollArea:focus { border: 1px solid %accent%; border-radius: 6px; }
QWidget#FindBar { background: %panelBg%; border-bottom: 1px solid %border%; }
QWidget#FindBar QLineEdit { padding: 4px 8px; border-radius: 6px; }
QWidget#FindBar QLineEdit:focus { border: 2px solid %accent%; padding: 3px 7px; }
QWidget#FindBar QToolButton { padding: 2px 4px; border-radius: 6px; }
QWidget#FindBar QPushButton { padding: 3px 8px; border-radius: 6px; font-size: 9pt; }
QWidget#FindBar QCheckBox { font-size: 9pt; spacing: 4px; }

/* 命令面板 */
QDialog#CommandPalette { background: %panelBg%; border: 1px solid %border%; }
QLineEdit#CommandPaletteInput { padding: 8px 12px; border-radius: 8px; }
QLineEdit#CommandPaletteInput:focus { border: 2px solid %accent%; padding: 7px 11px; }
QListWidget#CommandPaletteList { background: transparent; border: none; padding: 2px 0px; }
QListWidget#CommandPaletteList:focus { border: none; }
QListWidget#CommandPaletteList::item { padding: 7px 10px; border-radius: 6px; margin: 1px 0px; }
QListWidget#CommandPaletteList::item:hover { background: %hover%; }
QListWidget#CommandPaletteList::item:selected { background: %accentSoft%; color: %accent%; }
QWidget#SearchPanel { background: %sidebarBg%; }
QToolTip { background: %panelBg%; color: %text%; border: 1px solid %border%; padding: 5px 7px; }

/* 链接面板 */
QWidget#BacklinksPanel { background: %sidebarBg%; }
QTreeWidget#BacklinksTree { background: %sidebarBg%; color: %text%; border: none; padding: 2px 2px; outline: 0; }
QTreeWidget#BacklinksTree::item { padding: 6px 3px; border-radius: 6px; }
QTreeWidget#BacklinksTree::item:hover { background: %hover%; }
QTreeWidget#BacklinksTree::item:selected { background: %selection%; color: %text%; }
QTreeWidget#BacklinksTree:focus { border: 1px solid %accent%; border-radius: 6px; padding: 1px 1px; }

/* 数据库视图 */
QDialog#DatabaseViewDialog { background: %windowBg%; }
QLineEdit#DatabaseSearch { padding: 6px 10px; }
QLineEdit#DatabaseSearch:focus { border: 2px solid %accent%; padding: 5px 9px; }
QComboBox#DatabaseTagFilter { padding: 5px 10px; min-height: 20px; }
QComboBox#DatabaseTagFilter:focus, QComboBox#DatabaseTagFilter:on { border: 2px solid %accent%; padding: 4px 9px; }
QLabel#DatabaseCountLabel { color: %accent%; background: %accentSoft%; border: 1px solid %accentBorder%; border-radius: 11px; padding: 4px 10px; font-size: 9pt; font-weight: bold; }
QTreeWidget#DatabaseTree { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 8px; padding: 4px 2px; alternate-background-color: %rowAlt%; }
QTreeWidget#DatabaseTree::item { padding: 6px 5px; border-radius: 5px; }
QTreeWidget#DatabaseTree::item:hover { background: %hover%; }
QTreeWidget#DatabaseTree::item:selected { background: %selection%; color: %text%; }
QTreeWidget#DatabaseTree:focus { border: 2px solid %accent%; padding: 3px 1px; }
QTreeWidget#DatabaseTree QHeaderView { background: %panelBg%; }

/* 闪卡复习 */
QDialog#FlashcardDialog { background: %windowBg%; }
QLabel#FlashcardProgressLabel { color: %muted%; font-size: 9pt; font-weight: bold; }
QDialog#FlashcardDialog QProgressBar { background: %border%; border: none; border-radius: 3px; min-height: 6px; max-height: 6px; }
QDialog#FlashcardDialog QProgressBar::chunk { background: %accent%; border-radius: 3px; }
QFrame#FlashcardCardFrame { background: %panelBg%; border: 1px solid %border%; border-radius: 12px; }
QScrollArea#FlashcardCardScroll { background: transparent; border: none; }
QScrollArea#FlashcardCardScroll > QWidget > QWidget { background: transparent; }
QWidget#FlashcardCardContent { background: transparent; }
QLabel#FlashcardQuestionLabel { color: %text%; font-size: 17pt; font-weight: bold; }
QLabel#FlashcardAnswerLabel { color: %text%; font-size: 12pt; border-top: 1px solid %border%; padding-top: 12px; }
QPushButton#FlashcardShowAnswerButton { background: %accent%; color: %accentText%; border: 1px solid %accent%; border-radius: 9px; padding: 8px 16px; font-weight: bold; }
QPushButton#FlashcardShowAnswerButton:hover { background: %accentHover%; border-color: %accentHover%; }
QPushButton#FlashcardShowAnswerButton:pressed { background: %accentPressed%; border-color: %accentPressed%; }
QPushButton#FlashcardShowAnswerButton:focus { border: 2px solid %text%; padding: 7px 15px; }
QPushButton#FlashcardAgainButton, QPushButton#FlashcardHardButton, QPushButton#FlashcardGoodButton, QPushButton#FlashcardEasyButton { border-radius: 9px; padding: 8px 12px; font-weight: bold; }
QPushButton#FlashcardAgainButton { background: %gradeAgainBg%; color: %gradeAgainFg%; border: 1px solid %gradeAgainBorder%; }
QPushButton#FlashcardAgainButton:hover { background: %gradeAgainBgHover%; border-color: %gradeAgainFg%; }
QPushButton#FlashcardAgainButton:pressed { background: %gradeAgainBgPressed%; border-color: %gradeAgainFg%; }
QPushButton#FlashcardHardButton { background: %gradeHardBg%; color: %gradeHardFg%; border: 1px solid %gradeHardBorder%; }
QPushButton#FlashcardHardButton:hover { background: %gradeHardBgHover%; border-color: %gradeHardFg%; }
QPushButton#FlashcardHardButton:pressed { background: %gradeHardBgPressed%; border-color: %gradeHardFg%; }
QPushButton#FlashcardGoodButton { background: %gradeGoodBg%; color: %gradeGoodFg%; border: 1px solid %gradeGoodBorder%; }
QPushButton#FlashcardGoodButton:hover { background: %gradeGoodBgHover%; border-color: %gradeGoodFg%; }
QPushButton#FlashcardGoodButton:pressed { background: %gradeGoodBgPressed%; border-color: %gradeGoodFg%; }
QPushButton#FlashcardEasyButton { background: %gradeEasyBg%; color: %gradeEasyFg%; border: 1px solid %gradeEasyBorder%; }
QPushButton#FlashcardEasyButton:hover { background: %gradeEasyBgHover%; border-color: %gradeEasyFg%; }
QPushButton#FlashcardEasyButton:pressed { background: %gradeEasyBgPressed%; border-color: %gradeEasyFg%; }
QPushButton#FlashcardAgainButton:focus, QPushButton#FlashcardHardButton:focus, QPushButton#FlashcardGoodButton:focus, QPushButton#FlashcardEasyButton:focus { border: 2px solid %accent%; padding: 7px 11px; }
QPushButton#FlashcardAgainButton:disabled, QPushButton#FlashcardHardButton:disabled, QPushButton#FlashcardGoodButton:disabled, QPushButton#FlashcardEasyButton:disabled { background: %panelBg%; color: %muted%; border: 1px solid %border%; font-weight: normal; }
QLabel#FlashcardFinishedLabel { color: %accent%; font-size: 18pt; font-weight: bold; }
QDialog#FlashcardDialog QLabel[subtitle="true"] { color: %muted%; font-size: 10pt; }

/* 模板片段 */
QDialog#TemplateDialog { background: %windowBg%; }
QLineEdit#TemplateSearch { padding: 6px 10px; }
QLineEdit#TemplateSearch:focus { border: 2px solid %accent%; padding: 5px 9px; }
QListWidget#TemplateList { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 8px; padding: 4px; outline: 0; }
QListWidget#TemplateList:focus { border: 2px solid %accent%; padding: 3px; }
QListWidget#TemplateList::item { padding: 7px 8px; border-radius: 6px; }
QListWidget#TemplateList::item:hover { background: %hover%; }
QListWidget#TemplateList::item:selected { background: %accentSoft%; color: %accent%; }
QPlainTextEdit#TemplateContentEdit { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 8px; padding: 8px; font-family: "JetBrains Mono", "DejaVu Sans Mono", "Cascadia Code", "Consolas", "Menlo", monospace; font-size: 10pt; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QPlainTextEdit#TemplateContentEdit:focus { border: 2px solid %accent%; padding: 7px; }
QLabel#TemplateTitleLabel { color: %text%; font-size: 15pt; font-weight: 700; }
QLabel#TemplateSubtitleLabel { color: %muted%; font-size: 9pt; }
QLabel#TemplateHintLabel { color: %muted%; font-size: 9pt; }
QLabel#TemplateStatusLabel { color: %muted%; font-size: 9pt; font-weight: bold; }
QLabel#TemplateStatusLabel[tone="info"] { color: %accent%; }
QLabel#TemplateStatusLabel[tone="error"] { color: %gradeAgainFg%; }
QPushButton#TemplateInsertButton { background: %accentSoft%; color: %accent%; border: 1px solid %accentBorder%; font-weight: bold; }
QPushButton#TemplateInsertButton:hover { background: %accentSoftHover%; border-color: %accent%; }
QPushButton#TemplateInsertButton:pressed { background: %accentSoftPressed%; border-color: %accent%; }
QPushButton#TemplateInsertButton:focus { border: 2px solid %accent%; padding: 4px 13px; }
QPushButton#TemplateInsertButton:disabled { background: %panelBg%; color: %muted%; border-color: %border%; }
QPushButton#TemplateDeleteButton { color: %gradeAgainFg%; }
QPushButton#TemplateDeleteButton:hover { background: %gradeAgainBg%; border-color: %gradeAgainBorder%; }
QPushButton#TemplateDeleteButton:pressed { background: %gradeAgainBgPressed%; border-color: %gradeAgainBorder%; }

/* 图片查看器 */
QDialog#ImageViewerDialog { background: %windowBg%; }
QWidget#ImageViewerBar { background: %panelBg%; border-bottom: 1px solid %border%; }
QLabel#ImageViewerTitle { color: %text%; font-weight: bold; }
QLabel#ImageViewerInfo { color: %muted%; }
)QSS");

    // 语义色（闪卡评分四档）：浅色主题用深色前景 + 浅淡底色，深色主题用浅色前景 + 半透明底色
    struct GradeColors {
        QColor foreground;
        QColor base;
    };
    auto makeGrade = [this](const QColor& lightFg,
                            const QColor& lightBase,
                            const QColor& darkFg,
                            const QColor& darkBase) {
        GradeColors colors;
        colors.foreground = dark ? darkFg : lightFg;
        colors.base = dark ? darkBase : lightBase;
        return colors;
    };
    const GradeColors gradeAgain = makeGrade(QColor(QStringLiteral("#B42318")),
                                             QColor(QStringLiteral("#D9534F")),
                                             QColor(QStringLiteral("#F29B95")),
                                             QColor(QStringLiteral("#F06A65")));
    const GradeColors gradeHard = makeGrade(QColor(QStringLiteral("#9A5B00")),
                                            QColor(QStringLiteral("#D98E2B")),
                                            QColor(QStringLiteral("#F0BE73")),
                                            QColor(QStringLiteral("#E3A04A")));
    const GradeColors gradeGood = makeGrade(QColor(QStringLiteral("#1D5FA8")),
                                            QColor(QStringLiteral("#3D86D9")),
                                            QColor(QStringLiteral("#8DBBF5")),
                                            QColor(QStringLiteral("#5B9BE8")));
    const GradeColors gradeEasy = makeGrade(QColor(QStringLiteral("#1E7A4B")),
                                            QColor(QStringLiteral("#3FA36B")),
                                            QColor(QStringLiteral("#85D6A9")),
                                            QColor(QStringLiteral("#4CB782")));
    const QColor accentText = bestTextOnColor(accent);
    const QString checkImage = checkGlyphImageRule(accentText);
    const QString comboArrow = comboArrowImageRule(ensureContrast(muted, editorBg, 4.5));
    const QColor accentHover = dark ? accent.lighter(110) : accent.darker(108);
    const QColor accentPressed = dark ? accent.lighter(118) : accent.darker(118);
    const QColor rowAlt = mixColors(panelBg, text, 0.06);

    qss.replace(QStringLiteral("%windowBg%"), hex(windowBg));
    qss.replace(QStringLiteral("%panelBg%"), hex(panelBg));
    qss.replace(QStringLiteral("%sidebarBg%"), hex(sidebarBg));
    qss.replace(QStringLiteral("%editorBg%"), hex(editorBg));
    qss.replace(QStringLiteral("%previewBg%"), hex(previewBg));
    qss.replace(QStringLiteral("%previewText%"), hex(previewText));
    qss.replace(QStringLiteral("%previewCodeBg%"), hex(previewCodeBg));
    qss.replace(QStringLiteral("%editorText%"), hex(editorText));
    qss.replace(QStringLiteral("%editorSelection%"), hex(editorSelection));
    qss.replace(QStringLiteral("%border%"), hex(border));
    qss.replace(QStringLiteral("%text%"), hex(text));
    qss.replace(QStringLiteral("%muted%"), hex(muted));
    qss.replace(QStringLiteral("%accent%"), hex(accent));
    qss.replace(QStringLiteral("%accentText%"), hex(accentText));
    qss.replace(QStringLiteral("%checkImage%"), checkImage);
    qss.replace(QStringLiteral("%comboArrow%"), comboArrow);
    qss.replace(QStringLiteral("%accentHover%"), hex(accentHover));
    qss.replace(QStringLiteral("%accentPressed%"), hex(accentPressed));
    qss.replace(QStringLiteral("%accentSoft%"), rgba(accent, 38));
    qss.replace(QStringLiteral("%accentSoftHover%"), rgba(accent, 62));
    qss.replace(QStringLiteral("%accentSoftPressed%"), rgba(accent, 86));
    qss.replace(QStringLiteral("%accentBorder%"), rgba(accent, 100));
    qss.replace(QStringLiteral("%hover%"), hex(hover));
    qss.replace(QStringLiteral("%selection%"), hex(selection));
    qss.replace(QStringLiteral("%rowAlt%"), hex(rowAlt));
    qss.replace(QStringLiteral("%scrollHover%"), rgba(text, 120));
    qss.replace(QStringLiteral("%scroll%"), rgba(text, 55));

    auto replaceGrade = [&qss, this](const QString& name, const GradeColors& colors) {
        qss.replace(QStringLiteral("%grade%1Fg%").arg(name), hex(colors.foreground));
        qss.replace(QStringLiteral("%grade%1Bg%").arg(name), rgba(colors.base, dark ? 42 : 24));
        qss.replace(QStringLiteral("%grade%1BgHover%").arg(name), rgba(colors.base, dark ? 62 : 40));
        qss.replace(QStringLiteral("%grade%1BgPressed%").arg(name), rgba(colors.base, dark ? 86 : 60));
        qss.replace(QStringLiteral("%grade%1Border%").arg(name), rgba(colors.base, 105));
    };
    replaceGrade(QStringLiteral("Again"), gradeAgain);
    replaceGrade(QStringLiteral("Hard"), gradeHard);
    replaceGrade(QStringLiteral("Good"), gradeGood);
    replaceGrade(QStringLiteral("Easy"), gradeEasy);
    return qss;
}

QString Theme::previewCss(int fontPt) const
{
    const int base = qMax(8, fontPt);
    const int h1 = qRound(base * h1Scale);
    const int h2 = qRound(base * h2Scale);
    const int h3 = qRound(base * h3Scale);
    const int h4 = qRound(base * h4Scale);
    const int h5 = qRound(base * h5Scale);
    const int h6 = qRound(base * h6Scale);
    const int code = qMax(8, qRound(base * codeScale));
    const int codeBlock = qMax(8, qRound(base * codeBlockScale));
    const int table = qMax(8, qRound(base * tableScale));

    QString css = QStringLiteral(R"CSS(
body, p, li, td, th { color: %text%; font-family: "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Microsoft YaHei", "PingFang SC", "WenQuanYi Micro Hei", sans-serif; font-size: %base%pt; }
h1, h2, h3, h4, h5, h6 { font-family: "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Microsoft YaHei", "PingFang SC", sans-serif; }
p { margin-top: 7px; margin-bottom: 11px; }
h1 { %h1align%color: %heading%; font-size: %h1%pt; font-weight: 600; margin-top: 20px; margin-bottom: 12px; }
h2 { color: %heading%; font-size: %h2%pt; font-weight: 600; margin-top: 18px; margin-bottom: 8px; }
h3 { color: %heading%; font-size: %h3%pt; font-weight: 600; margin-top: 15px; margin-bottom: 6px; }
h4 { color: %heading%; font-size: %h4%pt; font-weight: 600; margin-top: 13px; margin-bottom: 6px; }
h5 { color: %heading%; font-size: %h5%pt; font-weight: 600; margin-top: 11px; margin-bottom: 4px; }
h6 { color: %muted%; font-size: %h6%pt; font-weight: 600; margin-top: 10px; margin-bottom: 4px; }
a { color: %accent%; text-decoration: underline; }
code { font-family: "JetBrains Mono", "DejaVu Sans Mono", "Cascadia Code", "Consolas", "Menlo", monospace; font-size: %code%pt; color: %codeFg%; background-color: %codeBg%; }
pre { font-family: "JetBrains Mono", "DejaVu Sans Mono", "Cascadia Code", "Consolas", "Menlo", monospace; font-size: %codeBlock%pt; color: %codeFg%; background-color: %codeBg%; margin-top: 8px; margin-bottom: 12px; padding: 12px; white-space: pre-wrap; }
blockquote { color: %muted%; margin-left: 0px; margin-right: 0px; padding-left: 14px; border-left: 3px solid %accent%; }
ul, ol { margin-top: 4px; margin-bottom: 9px; }
li { margin-top: 3px; margin-bottom: 3px; }
table { border-collapse: collapse; margin-top: 10px; margin-bottom: 12px; font-size: %table%pt; }
th { background-color: %codeBg%; color: %heading%; border: 1px solid %border%; padding: 7px 11px; font-weight: 600; font-size: %table%pt; }
td { border: 1px solid %border%; padding: 7px 11px; font-size: %table%pt; }
hr { color: %border%; background-color: %border%; height: 1px; border: none; margin-top: 14px; margin-bottom: 14px; }
s { text-decoration: line-through; }
img { max-width: 100%; }
)CSS");
    if (!previewExtraCss.trimmed().isEmpty()) {
        // Qt 默认样式表忽略 body 选择器，把主题的 body 规则展开到 p/li/td/th
        QString extra = previewExtraCss;
        extra.replace(QStringLiteral("body {"), QStringLiteral("body, p, li, td, th {"));
        css += QLatin1Char('\n') + extra + QLatin1Char('\n');
    }
    // Qt 中 <pre><code> 同时命中 code 规则，最后显式覆盖代码块字体/字号/颜色
    css += QStringLiteral("\npre code { color: %preCodeFg%; background-color: %codeBg%; font-size: %codeBlock%pt; }\n");
    css.replace(QStringLiteral("%h1align%"), centeredH1 ? QStringLiteral("text-align: center; ")
                                                        : QString());
    css.replace(QStringLiteral("%text%"), hex(previewText));
    css.replace(QStringLiteral("%heading%"), hex(previewHeading));
    css.replace(QStringLiteral("%muted%"), hex(previewMuted));
    css.replace(QStringLiteral("%accent%"), hex(accent));
    css.replace(QStringLiteral("%codeFg%"), hex(mdCode));
    css.replace(QStringLiteral("%preCodeFg%"), hex(previewCodeBlockText.isValid() ? previewCodeBlockText : mdCode));
    css.replace(QStringLiteral("%codeBg%"), hex(previewCodeBg));
    css.replace(QStringLiteral("%border%"), hex(previewBorder));
    css.replace(QStringLiteral("%base%"), QString::number(base));
    css.replace(QStringLiteral("%h1%"), QString::number(h1));
    css.replace(QStringLiteral("%h2%"), QString::number(h2));
    css.replace(QStringLiteral("%h3%"), QString::number(h3));
    css.replace(QStringLiteral("%h4%"), QString::number(h4));
    css.replace(QStringLiteral("%h5%"), QString::number(h5));
    css.replace(QStringLiteral("%h6%"), QString::number(h6));
    css.replace(QStringLiteral("%code%"), QString::number(code));
    css.replace(QStringLiteral("%codeBlock%"), QString::number(codeBlock));
    css.replace(QStringLiteral("%table%"), QString::number(table));
    // 代码块装饰（Qt 预览由单元格表格 + 自绘圆角实现；HTML 导出直接使用此 CSS）
    QString blockRule = QStringLiteral("\npre { padding: %1px; margin-top: %2px; margin-bottom: %3px; background-color: %4; white-space: pre-wrap;")
                            .arg(codeBlockPadding)
                            .arg(codeBlockMarginTop)
                            .arg(codeBlockMarginBottom)
                            .arg(hex(previewCodeBg));
    if (codeBlockBorderColor.isValid() && codeBlockBorderWidth > 0) {
        blockRule += QStringLiteral(" border: %1px solid %2;")
                         .arg(codeBlockBorderWidth)
                         .arg(hex(codeBlockBorderColor));
    }
    if (codeBlockRadius > 0) {
        blockRule += QStringLiteral(" border-radius: %1px;").arg(codeBlockRadius);
    }
    blockRule += QStringLiteral(" }\n");
    css += blockRule;
    return css;
}

} // namespace qingmo
