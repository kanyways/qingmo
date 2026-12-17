// QingMo - 主题结构后处理实现（预览与导出共享）
#include "themehtml.h"

#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPair>
#include <QRegularExpression>
#include <QStringList>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextFrameFormat>
#include <QTextImageFormat>
#include <QTextTable>
#include <QTextTableCell>
#include <QTextTableCellFormat>
#include <QTextTableFormat>
#include <QUrl>
#include <QVector>

#include <functional>

namespace qingmo {

namespace {

/**
 * 把 HTML 中的 <pre><code> 代码块包进 1×1 表格。
 * Qt 富文本仅对表格单元格支持 border / padding / background-color（见 Qt Rich Text HTML Subset），
 * 而 <pre> 上的 CSS border 会被忽略；包裹后由 applyThemeDocumentFormatting 再写入 QTextTableCellFormat，
 * 圆角由预览自绘覆盖层补齐；HTML 导出则通过单元格内联 border-radius 直接呈现圆角。
 * 跳过 Mermaid 代码块（交给 processDiagrams）和已处于表格内的代码块（Qt 不支持嵌套表格）。
 */
QString wrapCodeBlocksAsTables(const QString& html, const Theme& theme)
{
    if (!html.contains(QStringLiteral("<pre><code"))) {
        return html;
    }
    static const QRegularExpression codeBlockRe(
        QStringLiteral("<pre><code([^>]*)>([\\s\\S]*?)</code></pre>"));
    static const QRegularExpression tableTagRe(
        QStringLiteral("<table\\b|</table\\s*>"), QRegularExpression::CaseInsensitiveOption);
    const QString bg = theme.previewCodeBg.isValid() ? theme.previewCodeBg.name()
                                                     : theme.previewBg.name();
    QString tdStyle = QStringLiteral("background-color:%1; padding:%2px;")
                          .arg(bg)
                          .arg(theme.codeBlockPadding);
    if (theme.codeBlockBorderColor.isValid() && theme.codeBlockBorderWidth > 0) {
        tdStyle += QStringLiteral(" border:%1px solid %2;")
                       .arg(theme.codeBlockBorderWidth)
                       .arg(theme.codeBlockBorderColor.name());
    } else {
        tdStyle += QStringLiteral(" border:none;");
    }
    if (theme.codeBlockRadius > 0) {
        tdStyle += QStringLiteral(" border-radius:%1px;").arg(theme.codeBlockRadius);
    }
    const QString preOpen = QStringLiteral(
        "<pre style=\"margin:0px; padding:0px; border:none; background-color:%1; white-space:pre-wrap;\">")
                                .arg(bg);
    QString out;
    out.reserve(html.size() + 512);
    int last = 0;
    int tableDepth = 0;
    int scanPos = 0;
    auto advanceTableDepth = [&](int endPos) {
        if (endPos <= scanPos) {
            return;
        }
        const QString slice = html.mid(scanPos, endPos - scanPos);
        QRegularExpressionMatchIterator tit = tableTagRe.globalMatch(slice);
        while (tit.hasNext()) {
            const QRegularExpressionMatch tm = tit.next();
            if (!tm.captured(0).startsWith(QLatin1String("</"))) {
                ++tableDepth;
            } else if (tableDepth > 0) {
                --tableDepth;
            }
        }
        scanPos = endPos;
    };
    QRegularExpressionMatchIterator it = codeBlockRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        advanceTableDepth(m.capturedStart());
        out += html.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();
        const QString attrs = m.captured(1);
        const bool mermaid = attrs.contains(QStringLiteral("mermaid"), Qt::CaseInsensitive);
        if (tableDepth > 0 || mermaid) {
            out += m.captured(0);
            continue;
        }
        const QString codeOpen = QStringLiteral("<code") + attrs
            + QStringLiteral(" style=\"background-color:%1;\">").arg(bg);
        QString codeContent = m.captured(2);
        // md4c 的围栏/缩进代码块内容以换行结尾；Qt 会把它解析成额外的空行，去掉末尾行终止符保持紧凑
        if (codeContent.endsWith(QLatin1String("\r\n"))) {
            codeContent.chop(2);
        } else if (codeContent.endsWith(QLatin1Char('\n'))) {
            codeContent.chop(1);
        }
        out += QStringLiteral(
                   "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin-top:%1px; margin-bottom:%2px;\">"
                   "<tr><td bgcolor=\"%3\" style=\"%4\">%5%6%7</code></pre></td></tr></table>")
                   .arg(theme.codeBlockMarginTop)
                   .arg(theme.codeBlockMarginBottom)
                   .arg(bg)
                   .arg(tdStyle)
                   .arg(preOpen)
                   .arg(codeOpen)
                   .arg(codeContent);
    }
    out += html.mid(last);
    return out;
}

QString chineseOrdinal(int n)
{
    static const QString digits[] = {
        QStringLiteral("零"), QStringLiteral("一"), QStringLiteral("二"), QStringLiteral("三"),
        QStringLiteral("四"), QStringLiteral("五"), QStringLiteral("六"), QStringLiteral("七"),
        QStringLiteral("八"), QStringLiteral("九")
    };
    if (n <= 0) {
        return QString::number(n);
    }
    if (n < 10) {
        return digits[n];
    }
    if (n == 10) {
        return QStringLiteral("十");
    }
    if (n < 20) {
        return QStringLiteral("十") + digits[n - 10];
    }
    if (n < 100) {
        return digits[n / 10] + QStringLiteral("十") + (n % 10 != 0 ? digits[n % 10] : QString());
    }
    return QString::number(n);
}

/** 公文主题：按 h2/h3/h4/h5 顺序自动添加「一、（一）1.（1）」编号。 */
QString gongwenNumberedHtml(const QString& html)
{
    static const QRegularExpression hRe(QStringLiteral("<h([1-6])>"));
    QString out;
    out.reserve(html.size() + 64);
    int last = 0;
    int h2 = 0;
    int h3 = 0;
    int h4 = 0;
    int h5 = 0;
    QRegularExpressionMatchIterator it = hRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += html.mid(last, m.capturedStart() - last);
        out += m.captured(0);
        const int level = m.captured(1).toInt();
        QString prefix;
        switch (level) {
        case 1:
            h2 = h3 = h4 = h5 = 0;
            break;
        case 2:
            ++h2;
            h3 = h4 = h5 = 0;
            prefix = chineseOrdinal(h2) + QStringLiteral("、");
            break;
        case 3:
            ++h3;
            h4 = h5 = 0;
            prefix = QStringLiteral("（") + chineseOrdinal(h3) + QStringLiteral("）");
            break;
        case 4:
            ++h4;
            h5 = 0;
            prefix = QString::number(h4) + QStringLiteral(".");
            break;
        case 5:
            ++h5;
            prefix = QStringLiteral("（") + QString::number(h5) + QStringLiteral("）");
            break;
        default:
            break;
        }
        out += prefix;
        last = m.capturedEnd();
    }
    out += html.mid(last);
    return out;
}

/** 解析 body 规则中的 font-family 列表（按出现顺序去引号）。 */
QStringList parseThemeBodyFamilies(const Theme& theme)
{
    QStringList families;
    if (theme.previewExtraCss.trimmed().isEmpty()) {
        return families;
    }
    static const QRegularExpression bodyRuleRe(
        QStringLiteral("(?:^|[}\\n])\\s*body\\s*(?:,[^{}]*)?\\{([^}]*)\\}"));
    static const QRegularExpression fontFamilyRe(
        QStringLiteral("font-family\\s*:\\s*([^;}]*)"),
        QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator rules = bodyRuleRe.globalMatch(theme.previewExtraCss);
    if (!rules.hasNext()) {
        return families;
    }
    const QRegularExpressionMatch rule = rules.next();
    const QRegularExpressionMatch fontMatch = fontFamilyRe.match(rule.captured(1));
    if (!fontMatch.hasMatch()) {
        return families;
    }
    const QStringList parts = fontMatch.captured(1).split(QLatin1Char(','));
    for (QString part : parts) {
        part = part.trimmed();
        if (part.isEmpty()) {
            continue;
        }
        if (part.size() >= 2
            && ((part.startsWith(QLatin1Char('"')) && part.endsWith(QLatin1Char('"')))
                || (part.startsWith(QLatin1Char('\'')) && part.endsWith(QLatin1Char('\''))))) {
            part = part.mid(1, part.size() - 2);
        }
        part.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        part.replace(QStringLiteral("\\'"), QStringLiteral("'"));
        part = part.trimmed();
        if (!part.isEmpty()) {
            families.append(part);
        }
    }
    return families;
}

bool hasChineseWritingSystem(const QString& family)
{
    if (family.isEmpty() || !QGuiApplication::instance()) {
        return false;
    }
    QFontDatabase db;
    const QList<QFontDatabase::WritingSystem> systems = db.writingSystems(family);
    return systems.contains(QFontDatabase::SimplifiedChinese)
           || systems.contains(QFontDatabase::TraditionalChinese);
}

} // namespace

QString themeBodyFontFamily(const Theme& theme)
{
    const QStringList defaults = {
        QStringLiteral("Noto Sans CJK SC"), QStringLiteral("Noto Sans SC"),
        QStringLiteral("Source Han Sans SC"), QStringLiteral("Microsoft YaHei"),
        QStringLiteral("PingFang SC"), QStringLiteral("WenQuanYi Micro Hei"),
        QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Noto Serif SC"),
        QStringLiteral("SimSun")
    };
    const QStringList declared = parseThemeBodyFamilies(theme);
    const QStringList candidates = declared.isEmpty() ? defaults : declared;
    if (!QGuiApplication::instance()) {
        return candidates.first();
    }
    // 数学公式 \text{} 含中文时需要 CJK 字体：优先选声明列表中支持中文的已安装字体
    for (const QString& family : candidates) {
        if (hasChineseWritingSystem(family)) {
            return family;
        }
    }
    for (const QString& family : candidates) {
        if (!family.isEmpty()) {
            return family;
        }
    }
    return QStringLiteral("Noto Sans CJK SC");
}

QString themeExportCss(const Theme& theme)
{
    QString css;
    const QString bg = theme.previewBg.isValid() ? theme.previewBg.name() : QString();
    const QString fg = theme.previewText.isValid() ? theme.previewText.name() : QString();
    if (!bg.isEmpty() || !fg.isEmpty()) {
        css += QStringLiteral("body {");
        if (!bg.isEmpty()) {
            css += QStringLiteral(" background-color: %1;").arg(bg);
        }
        if (!fg.isEmpty()) {
            css += QStringLiteral(" color: %1;").arg(fg);
        }
        css += QStringLiteral(" }\n");
    }
    if (theme.paragraphIndentEm > 0.0) {
        css += QStringLiteral("p { text-indent: %1em; }\n")
                   .arg(theme.paragraphIndentEm, 0, 'g', 6);
        css += QStringLiteral("td p, th p, li p, blockquote p { text-indent: 0; }\n");
    }
    if (theme.justifyText) {
        css += QStringLiteral("p { text-align: justify; }\n");
        css += QStringLiteral("td p, th p, li p { text-align: left; }\n");
    }
    return css;
}

QString applyThemeHtmlStructure(const QString& htmlIn, const Theme& theme, int fontPt)
{
    const int basePt = qMax(8, fontPt);
    QString html = htmlIn;
    if (theme.fullWidthTables) {
        html.replace(QStringLiteral("<table>"), QStringLiteral("<table width=\"100%\">"));
    }
    html.replace(QStringLiteral("<span class=\"task-checked\">"),
                 QStringLiteral("<span style=\"color:%1;\">").arg(theme.accent.name()));
    if (html.contains(QStringLiteral("qingmo-task://"))) {
        // 任务复选框链接：继承正文色、无下划线，避免被 a 规则染成蓝色
        static const QRegularExpression taskAnchorRe(
            QStringLiteral("<a href=\"(qingmo-task://[0-9]+)\" style=\"text-decoration:none;\">"));
        const QString taskColor = theme.previewText.isValid() ? theme.previewText.name()
                                                               : theme.accent.name();
        QString out;
        out.reserve(html.size() + 128);
        int last = 0;
        QRegularExpressionMatchIterator it = taskAnchorRe.globalMatch(html);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out += html.mid(last, m.capturedStart() - last);
            out += QStringLiteral("<a href=\"%1\" style=\"text-decoration:none; color:%2;\">")
                       .arg(m.captured(1), taskColor);
            last = m.capturedEnd();
        }
        out += html.mid(last);
        html = out;
    }
    if (theme.hrColor.isValid()) {
        static const QRegularExpression hrRe(QStringLiteral("<hr\\s*/?>"));
        const QString color = theme.hrColor.name();
        html.replace(hrRe,
                     QStringLiteral("<p style=\"background-color:") + color + QStringLiteral("; color:")
                         + color + QStringLiteral("; margin-top:") + QString::number(theme.hrMarginTop)
                         + QStringLiteral("px; margin-bottom:") + QString::number(theme.hrMarginBottom)
                         + QStringLiteral("px; line-height:") + QString::number(theme.hrThickness)
                         + QStringLiteral("px;\"><span style=\"font-size:1pt;\">&#160;</span></p>"));
    }
    if (theme.h2BarColor.isValid() && html.contains(QStringLiteral("<h2>"))) {
        // Purple 风格：h2 左侧 0.4em 竖条 + 底部 1px 横线（Qt 不绘制块级 border，用两列表格模拟）
        static const QRegularExpression h2BarRe(QStringLiteral("<h2>([\\s\\S]*?)</h2>"));
        const QString color = theme.h2BarColor.name();
        const int h2Pt = qMax(8, qRound(basePt * theme.h2Scale));
        const int barWidth = qMax(4, qRound(h2Pt * (96.0 / 72.0) * 0.4));
        QString out;
        out.reserve(html.size() + 384);
        int last = 0;
        QRegularExpressionMatchIterator it = h2BarRe.globalMatch(html);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out += html.mid(last, m.capturedStart() - last);
            out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                  "style=\"margin-top:20px; margin-bottom:2px;\">"
                                  "<tr><td width=\"%1\" style=\"background-color:%2; width:%1px; "
                                  "padding:0px; border:none; font-size:1pt;\">&#160;</td>"
                                  "<td style=\"padding-left:8px; padding-top:0px; padding-bottom:0px; "
                                  "padding-right:0px; border:none;\">"
                                  "<h2 style=\"margin-top:0px; margin-bottom:0px; line-height:130%;\">%3</h2>"
                                  "</td></tr></table>")
                       .arg(barWidth)
                       .arg(color)
                       .arg(m.captured(1));
            out += QStringLiteral("<p style=\"background-color:") + color + QStringLiteral("; color:")
                + color
                + QStringLiteral("; margin-top:0px; margin-bottom:14px; line-height:1px;\">"
                                 "<span style=\"font-size:1pt;\">&#160;</span></p>");
            last = m.capturedEnd();
        }
        out += html.mid(last);
        html = out;
    }
    if (theme.h1UnderlineColor.isValid() && html.contains(QStringLiteral("<h1>"))) {
        // Purple 风格：h1 下方居中短横线（6rem 宽）
        static const QRegularExpression h1Re(QStringLiteral("<h1>([\\s\\S]*?)</h1>"));
        const int width = qMax(48, qRound(basePt * (96.0 / 72.0) * 6.0));
        const QString color = theme.h1UnderlineColor.name();
        QString out;
        out.reserve(html.size() + 192);
        int last = 0;
        QRegularExpressionMatchIterator it = h1Re.globalMatch(html);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out += html.mid(last, m.capturedEnd() - last);
            out += QStringLiteral("<table align=\"center\" width=\"") + QString::number(width)
                + QStringLiteral("\" cellspacing=\"0\" cellpadding=\"0\" "
                                 "style=\"margin-top:2px; margin-bottom:26px;\">"
                                 "<tr><td style=\"background-color:")
                + color
                + QStringLiteral("; font-size:1pt; padding:0px; border:none;\">&#160;</td></tr></table>");
            last = m.capturedEnd();
        }
        out += html.mid(last);
        html = out;
    }
    if (theme.h2PillBg.isValid() && theme.h2PillFg.isValid()) {
        static const QRegularExpression h2Re(QStringLiteral("<h2>([\\s\\S]*?)</h2>"));
        QString out;
        out.reserve(html.size() + 128);
        int last = 0;
        QRegularExpressionMatchIterator it = h2Re.globalMatch(html);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out += html.mid(last, m.capturedStart() - last);
            out += QStringLiteral("<h2><span style=\"background-color:%1; color:%2;\">&#160;&#160;%3&#160;&#160;</span></h2>")
                       .arg(theme.h2PillBg.name(), theme.h2PillFg.name(), m.captured(1));
            last = m.capturedEnd();
        }
        out += html.mid(last);
        html = out;
    }
    if (theme.autoHeadingNumbers) {
        html = gongwenNumberedHtml(html);
    }
    if (theme.quoteBarColor.isValid() && html.contains(QStringLiteral("<blockquote>"))) {
        // Qt 富文本不支持 CSS border-left：把引用块转成两列表格，左列作为主题色竖条
        static const QRegularExpression bqRe(
            QStringLiteral("<blockquote>((?:(?!<blockquote>)[\\s\\S])*?)</blockquote>"));
        const QString panelBg = theme.quotePanelBg.isValid() ? theme.quotePanelBg.name()
                                                              : theme.previewBg.name();
        QString cellStyle = QStringLiteral("background-color:") + panelBg
            + QStringLiteral("; padding:") + QString::number(theme.quotePadTop)
            + QStringLiteral("px ") + QString::number(theme.quotePadRight)
            + QStringLiteral("px ") + QString::number(theme.quotePadBottom)
            + QStringLiteral("px ") + QString::number(theme.quotePadLeft)
            + QStringLiteral("px; border:none;");
        if (theme.quoteFontScale > 0.0) {
            cellStyle += QStringLiteral(" font-size:")
                + QString::number(qMax(8, qRound(basePt * theme.quoteFontScale)))
                + QStringLiteral("pt;");
        }
        if (theme.quoteTextColor.isValid()) {
            cellStyle += QStringLiteral(" color:%1;").arg(theme.quoteTextColor.name());
        }
        if (!theme.quoteFontFamily.isEmpty()) {
            QString family = theme.quoteFontFamily;
            family.replace(QLatin1Char('\''), QStringLiteral("\\'"));
            cellStyle += QStringLiteral(" font-family:'%1';").arg(family);
        }
        const QString replacementPattern = QStringLiteral(
            "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin-top:%1px; margin-bottom:%2px;\">"
            "<tr><td width=\"%3\" style=\"background-color:%4; width:%3px; font-size:1pt; padding:0px; border:none;\">&#160;</td>"
            "<td style=\"%5\">%6</td></tr></table>")
            .arg(theme.quoteMarginTop)
            .arg(theme.quoteMarginBottom)
            .arg(theme.quoteBarWidth)
            .arg(theme.quoteBarColor.name())
            .arg(cellStyle)
            .arg(QStringLiteral("%7"));
        for (int guard = 0; guard < 16 && html.contains(QStringLiteral("<blockquote>")); ++guard) {
            QString out;
            out.reserve(html.size() + 128);
            int last = 0;
            int matches = 0;
            QRegularExpressionMatchIterator it = bqRe.globalMatch(html);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                out += html.mid(last, m.capturedStart() - last);
                if (m.captured(1).contains(QStringLiteral("<table"))) {
                    // Qt 富文本不支持嵌套表格：引用内已有表格时保留原始 blockquote
                    out += m.captured(0);
                } else {
                    out += replacementPattern.arg(m.captured(1));
                }
                last = m.capturedEnd();
                ++matches;
            }
            if (matches == 0) {
                break;
            }
            out += html.mid(last);
            html = out;
        }
    }
    // 代码块转 1×1 表格（Qt 表格单元格支持圆角/边框/内边距所需的结构化格式；Mermaid 留给 processDiagrams）
    html = wrapCodeBlocksAsTables(html, theme);
    return html;
}

void applyThemeDocumentColumn(QTextDocument* doc, const Theme& theme, int fontPt)
{
    if (!doc) {
        return;
    }
    // Qt 把 documentMargin 存在根框架左右边距里，这里必须保留基础页边距
    const qreal docMargin = doc->documentMargin();
    qreal margin = docMargin;
    if (theme.previewMaxColumns > 0) {
        const qreal emPx = qMax(8, fontPt) * (96.0 / 72.0);
        const qreal desired = theme.previewMaxColumns * emPx;
        const qreal docWidth = doc->textWidth();
        if (docWidth > desired + 2.0 * docMargin) {
            margin = (docWidth - desired) / 2.0;
        }
    }
    QTextFrameFormat ff = doc->rootFrame()->frameFormat();
    if (qAbs(ff.leftMargin() - margin) > 0.5 || qAbs(ff.rightMargin() - margin) > 0.5) {
        ff.setLeftMargin(margin);
        ff.setRightMargin(margin);
        doc->rootFrame()->setFrameFormat(ff);
    }
}

void applyThemeDocumentFormatting(QTextDocument* doc, const Theme& theme, int fontPt)
{
    if (!doc) {
        return;
    }
    const int basePt = qMax(8, fontPt);
    QFont baseFont = doc->defaultFont();
    if (!qFuzzyCompare(baseFont.pointSizeF(), static_cast<qreal>(basePt))) {
        baseFont.setPointSizeF(basePt);
        doc->setDefaultFont(baseFont);
    }

    // 识别 applyThemeHtmlStructure 包裹生成的代码块表格：写入单元格边框/背景/内边距与圆角标记
    QVector<QPair<int, int>> codeBlockRanges;
    {
        bool hasRoundedCodeBlock = false;
        std::function<void(QTextFrame*)> walkTables = [&](QTextFrame* frame) {
            for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
                QTextFrame* child = it.currentFrame();
                if (!child) {
                    continue;
                }
                if (QTextTable* table = qobject_cast<QTextTable*>(child)) {
                    bool isCodeTable = table->rows() == 1 && table->columns() == 1
                        && table->format().width().type() == QTextLength::PercentageLength
                        && qAbs(table->format().width().value(100.0) - 100.0) < 0.5;
                    QTextTableCell cell;
                    QTextTableCellFormat cf;
                    if (isCodeTable) {
                        cell = table->cellAt(0, 0);
                        cf = cell.format().toTableCellFormat();
                        const bool paddingMatch = qAbs(cf.topPadding() - theme.codeBlockPadding) < 0.5
                            && qAbs(cf.leftPadding() - theme.codeBlockPadding) < 0.5;
                        const bool bgMatch = cf.background().style() != Qt::NoBrush
                            && theme.previewCodeBg.isValid()
                            && cf.background().color().rgb() == theme.previewCodeBg.rgb();
                        const QTextBlock firstBlock = cell.firstCursorPosition().block();
                        const bool blockBgMatch = firstBlock.isValid()
                            && firstBlock.blockFormat().background().style() != Qt::NoBrush
                            && theme.previewCodeBg.isValid()
                            && firstBlock.blockFormat().background().color().rgb() == theme.previewCodeBg.rgb();
                        isCodeTable = paddingMatch && bgMatch && blockBgMatch;
                    }
                    if (isCodeTable) {
                        QTextTableFormat tf = table->format();
                        tf.setProperty(kThemeCodeBlockTableProperty, true);
                        tf.setProperty(kThemeCodeBlockRadiusProperty, theme.codeBlockRadius);
                        tf.setTopMargin(theme.codeBlockMarginTop);
                        tf.setBottomMargin(theme.codeBlockMarginBottom);
                        table->setFormat(tf);

                        cf.setBackground(theme.previewCodeBg);
                        cf.setPadding(theme.codeBlockPadding);
                        if (theme.codeBlockBorderColor.isValid() && theme.codeBlockBorderWidth > 0) {
                            const qreal borderWidth = theme.codeBlockBorderWidth;
                            cf.setTopBorder(borderWidth);
                            cf.setBottomBorder(borderWidth);
                            cf.setLeftBorder(borderWidth);
                            cf.setRightBorder(borderWidth);
                            cf.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
                            cf.setBorderBrush(theme.codeBlockBorderColor);
                        } else {
                            cf.setBorder(0);
                        }
                        cell.setFormat(cf);
                        codeBlockRanges.append(qMakePair(cell.firstPosition(), cell.lastPosition()));
                        if (theme.codeBlockRadius > 0) {
                            hasRoundedCodeBlock = true;
                        }
                    }
                }
                walkTables(child);
            }
        };
        walkTables(doc->rootFrame());
        doc->setProperty("qingmoRoundedCodeBlocks", hasRoundedCodeBlock);
    }

    const double indentEm = theme.paragraphIndentEm;
    const bool justify = theme.justifyText;
    const qreal indentPx = indentEm * basePt * (96.0 / 72.0);
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        QTextBlockFormat bf = block.blockFormat();
        const int level = bf.headingLevel();
        if (level > 0) {
            // Qt 解析 <h1>-<h6> 时写入 FontSizeAdjustment 会覆盖 CSS font-size，这里清除以还原主题字号
            struct PendingFormat {
                int start;
                int length;
                QTextCharFormat format;
            };
            QVector<PendingFormat> pending;
            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid()) {
                    continue;
                }
                QTextCharFormat cf = fragment.charFormat();
                if (cf.hasProperty(QTextFormat::FontSizeAdjustment)) {
                    cf.clearProperty(QTextFormat::FontSizeAdjustment);
                    pending.append({fragment.position(), fragment.length(), cf});
                }
            }
            for (const PendingFormat& p : pending) {
                QTextCursor c(doc);
                c.setPosition(p.start);
                c.setPosition(p.start + p.length, QTextCursor::KeepAnchor);
                c.setCharFormat(p.format);
            }
        }
        if (level > 0 && indentEm <= 0.0 && !justify) {
            continue;
        }
        if (indentEm <= 0.0 && !justify) {
            continue;
        }
        bool changed = false;
        // 仅含图片/公式的段落（整段为一个 ObjectReplacementCharacter）不缩进；含行内公式的正文段落仍需缩进
        QString blockText = block.text();
        blockText.remove(QChar::ObjectReplacementCharacter);
        if (level != 1 && block.textList() == nullptr && !blockText.trimmed().isEmpty()) {
            // Qt 富文本里表格单元格块通常只带 BlockAlignment 属性；普通段落可能因 margin:0 而无任何属性
            const bool isTableCell = bf.properties().size() == 1
                && bf.hasProperty(QTextFormat::BlockAlignment);
            bool inCodeBlock = false;
            for (const QPair<int, int>& range : codeBlockRanges) {
                if (block.position() >= range.first && block.position() < range.second) {
                    inCodeBlock = true;
                    break;
                }
            }
            const bool isCode = inCodeBlock
                || bf.hasProperty(QTextFormat::BlockCodeLanguage)
                || bf.hasProperty(QTextFormat::BlockCodeFence)
                || bf.hasProperty(QTextFormat::BlockNonBreakableLines)
                || (theme.previewCodeBg.isValid() && bf.background().style() != Qt::NoBrush
                    && bf.background().color() == theme.previewCodeBg);
            const bool isRule = bf.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)
                || (theme.hrColor.isValid() && bf.background().style() != Qt::NoBrush
                    && bf.background().color() == theme.hrColor);
            if (!isTableCell && !isCode && !isRule) {
                if (indentEm > 0.0 && qAbs(bf.textIndent() - indentPx) > 0.01) {
                    bf.setTextIndent(indentPx);
                    changed = true;
                }
                if (justify && level == 0
                    && (bf.alignment() & (Qt::AlignHCenter | Qt::AlignRight)) == 0
                    && bf.alignment() != Qt::AlignJustify) {
                    bf.setAlignment(Qt::AlignJustify);
                    changed = true;
                }
            }
        }
        if (changed) {
            QTextCursor c(block);
            c.setBlockFormat(bf);
        }
    }

    // Qt CSS 不支持 text-decoration-color：遍历 anchor fragment 程序化设置链接下划线色与样式；
    // 同时把数学公式图片设为垂直居中，避免基线偏移。
    struct LinkFormat {
        int start;
        int length;
        QTextCharFormat format;
    };
    QVector<LinkFormat> linkPending;
    const QColor underlineColor = theme.effectiveLinkUnderlineColor();
    const bool hasLinkColor = theme.linkColor.isValid();
    const QColor taskColor = theme.previewText.isValid() ? theme.previewText : theme.accent;
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) {
                continue;
            }
            QTextCharFormat cf = fragment.charFormat();
            if (cf.isImageFormat()) {
                QTextImageFormat img = cf.toImageFormat();
                if (QUrl(img.name()).scheme() == QLatin1String("qingmo-math")
                    && img.verticalAlignment() != QTextCharFormat::AlignMiddle) {
                    img.setVerticalAlignment(QTextCharFormat::AlignMiddle);
                    linkPending.append({fragment.position(), fragment.length(), img});
                }
                continue;
            }
            if (!cf.isAnchor() && !cf.hasProperty(QTextFormat::AnchorHref)) {
                continue;
            }
            const QString href = cf.anchorHref();
            if (href.startsWith(QLatin1String("qingmo-view://"))) {
                // 图表 / 本地图片包裹链接保持无下划线与原文字色
                continue;
            }
            if (href.startsWith(QLatin1String("qingmo-task://"))) {
                cf.setUnderlineStyle(QTextCharFormat::NoUnderline);
                cf.setForeground(taskColor);
            } else {
                cf.setUnderlineStyle(QTextCharFormat::SingleUnderline);
                cf.setUnderlineColor(underlineColor);
                if (hasLinkColor) {
                    cf.setForeground(theme.linkColor);
                }
            }
            linkPending.append({fragment.position(), fragment.length(), cf});
        }
    }
    for (const LinkFormat& p : linkPending) {
        QTextCursor c(doc);
        c.setPosition(p.start);
        c.setPosition(p.start + p.length, QTextCursor::KeepAnchor);
        c.setCharFormat(p.format);
    }
}

void applyThemeDocument(QTextDocument* doc, const Theme& theme, int fontPt)
{
    if (!doc) {
        return;
    }
    applyThemeDocumentColumn(doc, theme, fontPt);
    applyThemeDocumentFormatting(doc, theme, fontPt);
}

} // namespace qingmo
