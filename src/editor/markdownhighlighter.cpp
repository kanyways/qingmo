// QingMo - Markdown 语法高亮实现
#include "editor/markdownhighlighter.h"

namespace qingmo {

namespace {

// 高亮状态编码：0 普通；100+len 表示 ``` 围栏；200+len 表示 ~~~ 围栏
constexpr int kFenceBacktick = 100;
constexpr int kFenceTilde = 200;

} // namespace

MarkdownHighlighter::MarkdownHighlighter(QTextDocument* document)
    : QSyntaxHighlighter(document)
{
    headingRe_.setPattern(QStringLiteral("^ {0,3}#{1,6}([ \\t]|$)"));
    quoteRe_.setPattern(QStringLiteral("^ {0,3}(> ?)+"));
    listRe_.setPattern(QStringLiteral("^(\\s*)([-*+]|\\d+[.)])(\\s+)"));
    ruleRe_.setPattern(QStringLiteral("^ {0,3}([-*_])(\\s*\\1){2,}\\s*$"));
    inlineRe_.setPattern(QStringLiteral(
        "`[^`\\n]+`"
        "|!?\\[[^\\]\\n]*\\]\\([^)\\n]*\\)"
        "|\\*\\*\\*[^*\\n]+\\*\\*\\*"
        "|\\*\\*[^*\\n]+\\*\\*"
        "|__[^_\\n]+__"
        "|\\*[^*\\n]+\\*"
        "|_[^_\\n]+_"
        "|~~[^~\\n]+~~"));
    theme_ = makeTheme(ThemeKind::Light);
}

void MarkdownHighlighter::setTheme(const Theme& theme, bool reformat)
{
    theme_ = theme;
    if (reformat && active_) {
        rehighlight();
    }
}

void MarkdownHighlighter::setActive(bool active, bool reformat)
{
    if (active_ == active) {
        return;
    }
    active_ = active;
    if (reformat) {
        rehighlight();
    }
}

void MarkdownHighlighter::highlightBlock(const QString& text)
{
    if (!active_) {
        setCurrentBlockState(0);
        return;
    }
    const int previous = previousBlockState();
    const int len = text.size();

    // 1. 判断是否为围栏代码块
    int indent = 0;
    while (indent < len && indent < 4 && text.at(indent) == QLatin1Char(' ')) {
        ++indent;
    }
    QString fenceCandidate;
    if (indent <= 3 && indent < len) {
        const QChar c = text.at(indent);
        if (c == QLatin1Char('`') || c == QLatin1Char('~')) {
            int run = 0;
            while (indent + run < len && text.at(indent + run) == c) {
                ++run;
            }
            if (run >= 3) {
                fenceCandidate = text.mid(indent + run);
                const int state = (c == QLatin1Char('`') ? kFenceBacktick : kFenceTilde) + qMin(run, 99);
                if (previous >= kFenceBacktick) {
                    const QChar prevChar = previous >= kFenceTilde ? QLatin1Char('~') : QLatin1Char('`');
                    const int prevLen = previous >= kFenceTilde ? previous - kFenceTilde : previous - kFenceBacktick;
                    if (c == prevChar && run >= prevLen && fenceCandidate.trimmed().isEmpty()) {
                        QTextCharFormat fmt;
                        fmt.setForeground(theme_.mdCode);
                        fmt.setBackground(theme_.mdCodeBg);
                        setFormat(0, len, fmt);
                        setCurrentBlockState(0);
                        return;
                    }
                } else {
                    QTextCharFormat fmt;
                    fmt.setForeground(theme_.mdCode);
                    fmt.setBackground(theme_.mdCodeBg);
                    setFormat(0, len, fmt);
                    setCurrentBlockState(state);
                    return;
                }
            }
        }
    }

    if (previous >= kFenceBacktick) {
        QTextCharFormat fmt;
        fmt.setForeground(theme_.mdCode);
        fmt.setBackground(theme_.mdCodeBg);
        setFormat(0, len, fmt);
        setCurrentBlockState(previous);
        return;
    }
    setCurrentBlockState(0);

    if (len == 0) {
        return;
    }

    // 2. 块级规则
    QTextCharFormat fmt;

    if (headingRe_.match(text).hasMatch()) {
        fmt.setForeground(theme_.mdHeading);
        fmt.setFontWeight(QFont::DemiBold);
        setFormat(0, len, fmt);
    }

    QRegularExpressionMatch m = ruleRe_.match(text);
    if (m.hasMatch()) {
        fmt = QTextCharFormat();
        fmt.setForeground(theme_.mdQuote);
        setFormat(0, len, fmt);
        return;
    }

    m = quoteRe_.match(text);
    if (m.hasMatch() && m.capturedLength() > 0) {
        fmt = QTextCharFormat();
        fmt.setForeground(theme_.mdQuote);
        fmt.setFontItalic(true);
        setFormat(m.capturedStart(), m.capturedLength(), fmt);
    }

    m = listRe_.match(text);
    if (m.hasMatch() && m.capturedLength(2) > 0) {
        fmt = QTextCharFormat();
        fmt.setForeground(theme_.mdListMarker);
        fmt.setFontWeight(QFont::DemiBold);
        setFormat(m.capturedStart(2), m.capturedLength(2), fmt);
    }

    // 3. 行内规则
    QRegularExpressionMatchIterator it = inlineRe_.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch im = it.next();
        const QString token = im.captured();
        if (token.isEmpty()) {
            continue;
        }
        fmt = QTextCharFormat();
        if (token.startsWith(QLatin1Char('`'))) {
            fmt.setForeground(theme_.mdInlineCode);
            fmt.setBackground(theme_.mdInlineCodeBg);
        } else if (token.startsWith(QLatin1Char('!'))) {
            fmt.setForeground(theme_.mdLink);
        } else if (token.startsWith(QLatin1Char('['))) {
            fmt.setForeground(theme_.mdLink);
        } else if (token.startsWith(QStringLiteral("~~"))) {
            fmt.setForeground(theme_.mdQuote);
            fmt.setFontStrikeOut(true);
        } else {
            const bool triple = token.startsWith(QStringLiteral("***")) || token.startsWith(QStringLiteral("___"));
            const bool bold = triple || token.startsWith(QStringLiteral("**")) || token.startsWith(QStringLiteral("__"));
            fmt.setForeground(theme_.mdEmphasis);
            fmt.setFontWeight(bold ? QFont::DemiBold : QFont::Normal);
            fmt.setFontItalic(triple || !bold);
        }
        setFormat(im.capturedStart(), im.capturedLength(), fmt);
    }
}

} // namespace qingmo
