// QingMo - 自定义外观高级设置模型、CSS 安全清洗与主题接入辅助实现（纯 QtCore）
#include "core/appearancesettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QSettings>
#include <QStringList>
#include <QVariant>

#include <cmath>
#include <limits>

namespace qingmo {

namespace {

/** JSON format 标识。 */
const QString kAppearanceFormat = QStringLiteral("qingmo-appearance");

/** 写入错误信息（error 可为空）。 */
void setError(QString* error, const QString& message)
{
    if (error) {
        *error = message;
    }
}

/** 清空错误信息（error 可为空）。 */
void clearError(QString* error)
{
    if (error) {
        error->clear();
    }
}

/** 字体族中禁止出现的字符（控制字符另行判断）。 */
bool isForbiddenFontChar(QChar c)
{
    const ushort u = c.unicode();
    if (u < 0x20 || u == 0x7F) {
        return true;
    }
    static const QString forbidden = QStringLiteral("\"';,{}\\/<>");
    return forbidden.contains(c);
}

/** 校验字体族名称；合法返回空串，否则返回中文错误。 */
QString fontFamilyError(const QString& raw)
{
    if (raw.isEmpty()) {
        return QString();
    }
    for (const QChar& c : raw) {
        if (isForbiddenFontChar(c)) {
            if (c.unicode() < 0x20 || c.unicode() == 0x7F) {
                return QStringLiteral("字体族名称不能包含控制字符或换行");
            }
            return QStringLiteral("字体族名称包含非法字符（不允许引号、分号、逗号、花括号、斜杠或尖括号）");
        }
    }
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        return QString();
    }
    if (trimmed.size() > AppearanceSettings::kMaxFontFamilyChars) {
        return QStringLiteral("字体族名称不能超过 %1 个字符")
            .arg(AppearanceSettings::kMaxFontFamilyChars);
    }
    return QString();
}

/** 规范化字体族：非法或纯空白返回空串（跟随主题），否则折叠空白并去首尾空白。 */
QString normalizeFontFamily(const QString& raw)
{
    if (!fontFamilyError(raw).isEmpty()) {
        return QString();
    }
    return raw.simplified();
}

/** 行距值是否合法：0 或 [1.0, 2.5] 的有限数。 */
bool isLineHeightValid(double value)
{
    if (!std::isfinite(value)) {
        return false;
    }
    if (value == 0.0) {
        return true;
    }
    return value >= AppearanceSettings::kMinLineHeight
        && value <= AppearanceSettings::kMaxLineHeight;
}

/** 规范化行距：非法回退 0，合法保留两位小数并夹回范围。 */
double normalizeLineHeight(double value)
{
    if (!std::isfinite(value) || value == 0.0) {
        return 0.0;
    }
    if (value < AppearanceSettings::kMinLineHeight || value > AppearanceSettings::kMaxLineHeight) {
        return 0.0;
    }
    double rounded = std::round(value * 100.0) / 100.0;
    rounded = qBound(AppearanceSettings::kMinLineHeight, rounded, AppearanceSettings::kMaxLineHeight);
    return rounded;
}

/** 页边距是否合法：-1（跟随主题）或 [0, 120]。 */
bool isPageMarginValid(int value)
{
    return value == AppearanceSettings::kFollowThemePageMarginPx
        || (value >= AppearanceSettings::kMinPageMarginPx
            && value <= AppearanceSettings::kMaxPageMarginPx);
}

/** 规范化页边距：越界回退 -1（跟随主题）。 */
int normalizePageMargin(int value)
{
    if (value >= AppearanceSettings::kMinPageMarginPx
        && value <= AppearanceSettings::kMaxPageMarginPx) {
        return value;
    }
    return AppearanceSettings::kFollowThemePageMarginPx;
}

/** 将 CSS 字符串字面量加双引号并转义反斜杠/双引号。 */
QString quoteCssString(const QString& text)
{
    QString escaped = text;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"%1\"").arg(escaped);
}

/** 统一换行、去除 CSS 注释，并移除 `<` `>` 与控制字符，防止破坏 HTML style 结构。 */
QString stripCssCommentsAndHtmlChars(const QString& raw)
{
    QString normalized;
    normalized.reserve(raw.size());
    const int n = raw.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = raw.at(i);
        if (c == QLatin1Char('\r')) {
            if (i + 1 < n && raw.at(i + 1) == QLatin1Char('\n')) {
                ++i;
            }
            normalized.append(QLatin1Char('\n'));
        } else {
            normalized.append(c);
        }
    }

    QString noComments;
    noComments.reserve(normalized.size());
    const int m = normalized.size();
    int i = 0;
    while (i < m) {
        if (normalized.at(i) == QLatin1Char('/') && i + 1 < m
            && normalized.at(i + 1) == QLatin1Char('*')) {
            const int end = normalized.indexOf(QStringLiteral("*/"), i + 2);
            if (end < 0) {
                // 未闭合注释：丢弃到末尾
                break;
            }
            // 以空格替换注释，避免 exp/**/ression 之类拼接绕过仍可被识别
            noComments.append(QLatin1Char(' '));
            i = end + 2;
            continue;
        }
        noComments.append(normalized.at(i));
        ++i;
    }

    QString clean;
    clean.reserve(noComments.size());
    const int cleanLen = noComments.size();
    for (int idx = 0; idx < cleanLen; ++idx) {
        const QChar c = noComments.at(idx);
        const ushort u = c.unicode();
        // 将任何 <...> 片段替换为语句分隔符，防止 </style><script> 等结构逃逸；
        // 合法的 '>' 子选择器（如 .panel > a）保留，孤立 '<' 也替换为分隔符。
        if (c == QLatin1Char('<')) {
            const int end = noComments.indexOf(QLatin1Char('>'), idx + 1);
            if (end >= 0) {
                clean.append(QLatin1Char(';'));
                idx = end;
            } else {
                clean.append(QLatin1Char(';'));
            }
            continue;
        }
        if (u == 0) {
            continue;
        }
        if (u < 0x20 && c != QLatin1Char('\n') && c != QLatin1Char('\t')) {
            clean.append(QLatin1Char(' '));
            continue;
        }
        if (u == 0x7F) {
            continue;
        }
        clean.append(c);
    }
    return clean;
}

/** 从 start 起查找顶层 '{' 或 ';'（跳转引号、括号与转义）；返回位置或字符串长度。 */
int findTopLevelDelimiter(const QString& text, int start, bool* foundBrace)
{
    QChar quote;
    int paren = 0;
    const int n = text.size();
    for (int i = start; i < n; ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == quote && i > 0 && text.at(i - 1) != QLatin1Char('\\')) {
                quote = QChar();
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('\\')) {
            ++i;
            continue;
        }
        if (c == QLatin1Char('(')) {
            ++paren;
            continue;
        }
        if (c == QLatin1Char(')')) {
            if (paren > 0) {
                --paren;
            }
            continue;
        }
        if (paren == 0 && c == QLatin1Char('{')) {
            if (foundBrace) {
                *foundBrace = true;
            }
            return i;
        }
        if (paren == 0 && c == QLatin1Char(';')) {
            if (foundBrace) {
                *foundBrace = false;
            }
            return i;
        }
    }
    if (foundBrace) {
        *foundBrace = false;
    }
    return n;
}

/** 查找与 openIndex 处 '{' 匹配的 '}'（跳转引号/嵌套括号）；未闭合返回 -1。 */
int findMatchingBrace(const QString& text, int openIndex)
{
    QChar quote;
    int depth = 1;
    int paren = 0;
    const int n = text.size();
    for (int i = openIndex + 1; i < n; ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == quote && i > 0 && text.at(i - 1) != QLatin1Char('\\')) {
                quote = QChar();
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('\\')) {
            ++i;
            continue;
        }
        if (c == QLatin1Char('(')) {
            ++paren;
            continue;
        }
        if (c == QLatin1Char(')')) {
            if (paren > 0) {
                --paren;
            }
            continue;
        }
        if (paren > 0) {
            continue;
        }
        if (c == QLatin1Char('{')) {
            ++depth;
            continue;
        }
        if (c == QLatin1Char('}')) {
            --depth;
            if (depth == 0) {
                return i;
            }
        }
    }
    return -1;
}

/** 按顶层分号拆分声明（跳转引号与括号）。 */
QStringList splitDeclarations(const QString& block)
{
    QStringList parts;
    const int n = block.size();
    int start = 0;
    QChar quote;
    int paren = 0;
    for (int i = 0; i < n; ++i) {
        const QChar c = block.at(i);
        if (!quote.isNull()) {
            if (c == quote && i > 0 && block.at(i - 1) != QLatin1Char('\\')) {
                quote = QChar();
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('\\')) {
            ++i;
            continue;
        }
        if (c == QLatin1Char('(')) {
            ++paren;
            continue;
        }
        if (c == QLatin1Char(')')) {
            if (paren > 0) {
                --paren;
            }
            continue;
        }
        if (paren == 0 && c == QLatin1Char(';')) {
            parts.append(block.mid(start, i - start));
            start = i + 1;
        }
    }
    if (start < n) {
        parts.append(block.mid(start));
    }
    return parts;
}

/** 查找声明中首个顶层冒号（属性名与值分隔）；找不到返回 -1。 */
int findDeclarationColon(const QString& declaration)
{
    QChar quote;
    int paren = 0;
    const int n = declaration.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = declaration.at(i);
        if (!quote.isNull()) {
            if (c == quote && i > 0 && declaration.at(i - 1) != QLatin1Char('\\')) {
                quote = QChar();
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('\\')) {
            ++i;
            continue;
        }
        if (c == QLatin1Char('(')) {
            ++paren;
            continue;
        }
        if (c == QLatin1Char(')')) {
            if (paren > 0) {
                --paren;
            }
            continue;
        }
        if (paren == 0 && c == QLatin1Char(':')) {
            return i;
        }
    }
    return -1;
}

/** 属性名仅允许 ASCII 字母/数字/-/_，且不以数字开头。 */
bool isValidPropertyName(const QString& prop)
{
    if (prop.isEmpty()) {
        return false;
    }
    for (int i = 0; i < prop.size(); ++i) {
        const QChar c = prop.at(i);
        const ushort u = c.unicode();
        if (u >= 128) {
            return false;
        }
        const bool alpha = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
        const bool digit = (u >= '0' && u <= '9');
        if (!(alpha || digit || c == QLatin1Char('-') || c == QLatin1Char('_'))) {
            return false;
        }
        if (i == 0 && digit) {
            return false;
        }
    }
    return true;
}

/** 判断属性名是否属于脚本/绑定类危险属性。 */
bool isBannedProperty(const QString& propLower)
{
    static const QStringList banned = {
        QStringLiteral("behavior"),
        QStringLiteral("-moz-binding"),
        QStringLiteral("-ms-behavior"),
        QStringLiteral("-o-link"),
        QStringLiteral("-o-link-source"),
        QStringLiteral("binding"),
        QStringLiteral("-webkit-binding"),
    };
    if (banned.contains(propLower)) {
        return true;
    }
    return propLower.contains(QStringLiteral("behavior"))
        || propLower.contains(QStringLiteral("binding"))
        || propLower.contains(QStringLiteral("expression"));
}

/** 去除全部空白并转小写，用于检测可被空白/换行拆开的关键字。 */
QString compactLower(const QString& value)
{
    QString out;
    out.reserve(value.size());
    for (const QChar& c : value) {
        if (c.isSpace()) {
            continue;
        }
        out.append(c.toLower());
    }
    return out;
}

/** 判断声明值是否包含危险片段、反斜杠转义、外链资源或嵌套花括号。 */
bool isBannedValue(const QString& value)
{
    if (value.contains(QLatin1Char('\\'))) {
        return true;
    }
    if (value.contains(QLatin1Char('{')) || value.contains(QLatin1Char('}'))) {
        return true;
    }
    const QString compact = compactLower(value);
    static const QStringList banned = {
        QStringLiteral("expression("),
        QStringLiteral("javascript:"),
        QStringLiteral("vbscript:"),
        QStringLiteral("url("),
        QStringLiteral("@import"),
        QStringLiteral("-moz-binding"),
        QStringLiteral("behavior:"),
        QStringLiteral("binding:"),
        QStringLiteral("http:"),
        QStringLiteral("https:"),
        QStringLiteral("ftp:"),
        QStringLiteral("file:"),
        QStringLiteral("data:"),
        QStringLiteral("src("),
        QStringLiteral("image-set("),
    };
    for (const QString& token : banned) {
        if (compact.contains(token)) {
            return true;
        }
    }
    return false;
}

/** 判断字符串内引号是否成对闭合（用于丢弃破损引号声明）。 */
bool hasBalancedQuotes(const QString& text)
{
    QChar quote;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('\\')) {
            ++i;
            continue;
        }
        if (!quote.isNull()) {
            if (c == quote) {
                quote = QChar();
            }
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
        }
    }
    return quote.isNull();
}

/** 清洗声明列表，返回以空格连接的合法声明（每条带分号）；全被过滤时返回空串。 */
QString sanitizeDeclarationList(const QString& block)
{
    const QStringList parts = splitDeclarations(block);
    QStringList kept;
    for (const QString& rawPart : parts) {
        const QString decl = rawPart.trimmed();
        if (decl.isEmpty()) {
            continue;
        }
        if (decl.startsWith(QLatin1Char('@'))) {
            continue;
        }
        if (decl.contains(QLatin1Char('\\'))) {
            continue;
        }
        const int colon = findDeclarationColon(decl);
        if (colon <= 0) {
            continue;
        }
        const QString prop = decl.left(colon).trimmed();
        const QString value = decl.mid(colon + 1).trimmed();
        if (prop.isEmpty() || value.isEmpty()) {
            continue;
        }
        if (!isValidPropertyName(prop)) {
            continue;
        }
        if (isBannedProperty(prop.toLower())) {
            continue;
        }
        if (isBannedValue(value)) {
            continue;
        }
        if (!hasBalancedQuotes(value)) {
            continue;
        }
        kept.append(prop + QStringLiteral(": ") + value + QLatin1Char(';'));
    }
    return kept.join(QLatin1Char(' '));
}

/** 按顶层逗号拆分选择器列表（跳转引号、圆括号与方括号）。 */
QStringList splitSelectorTokens(const QString& selector)
{
    QStringList tokens;
    const int n = selector.size();
    int start = 0;
    QChar quote;
    int paren = 0;
    int bracket = 0;
    for (int i = 0; i < n; ++i) {
        const QChar c = selector.at(i);
        if (!quote.isNull()) {
            if (c == quote && i > 0 && selector.at(i - 1) != QLatin1Char('\\')) {
                quote = QChar();
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('(')) {
            ++paren;
            continue;
        }
        if (c == QLatin1Char(')')) {
            if (paren > 0) {
                --paren;
            }
            continue;
        }
        if (c == QLatin1Char('[')) {
            ++bracket;
            continue;
        }
        if (c == QLatin1Char(']')) {
            if (bracket > 0) {
                --bracket;
            }
            continue;
        }
        if (c == QLatin1Char(',') && paren == 0 && bracket == 0) {
            tokens.append(selector.mid(start, i - start).trimmed());
            start = i + 1;
        }
    }
    tokens.append(selector.mid(start).trimmed());
    return tokens;
}

/** Qt QTextDocument 正文有效选择器展开列表。 */
QString expandedBodySelector()
{
    return QStringLiteral("body, p, li, td, th");
}

/**
 * 重写单个选择器：body/html/:root 展开为 body, p, li, td, th；
 * body p、html body p、body > h1、body.foo 等去掉前缀 body/html。
 * 返回可能包含逗号的结果列表字符串。
 */
QString rewriteSingleSelector(const QString& token)
{
    QString rest = token.trimmed();
    if (rest.isEmpty()) {
        return QString();
    }
    static const QStringList prefixes = {
        QStringLiteral("body"),
        QStringLiteral("html"),
        QStringLiteral(":root"),
    };
    for (int guard = 0; guard < 4 && !rest.isEmpty(); ++guard) {
        bool stripped = false;
        const QString lower = rest.toLower();
        for (const QString& prefix : prefixes) {
            if (lower == prefix) {
                return expandedBodySelector();
            }
            if (!lower.startsWith(prefix)) {
                continue;
            }
            const int idx = prefix.size();
            if (idx >= lower.size()) {
                continue;
            }
            const QChar next = lower.at(idx);
            const bool allowedNext = next.isSpace() || next == QLatin1Char('>')
                || next == QLatin1Char('.') || next == QLatin1Char('#')
                || next == QLatin1Char(':') || next == QLatin1Char('[');
            if (!allowedNext) {
                continue;
            }
            QString remaining = rest.mid(idx).trimmed();
            if (remaining.startsWith(QLatin1Char('>'))) {
                remaining = remaining.mid(1).trimmed();
            }
            rest = remaining;
            stripped = true;
            break;
        }
        if (!stripped) {
            break;
        }
        if (rest.isEmpty()) {
            return expandedBodySelector();
        }
    }
    return rest;
}

/** 重写清洗后 CSS 的规则选择器，使其在 Qt QTextDocument 中生效。 */
QString rewriteSelectorsForQt(const QString& css)
{
    QString out;
    const int n = css.size();
    int i = 0;
    while (i < n) {
        int brace = -1;
        QChar quote;
        for (int j = i; j < n; ++j) {
            const QChar c = css.at(j);
            if (!quote.isNull()) {
                if (c == quote && j > 0 && css.at(j - 1) != QLatin1Char('\\')) {
                    quote = QChar();
                }
                continue;
            }
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = c;
                continue;
            }
            if (c == QLatin1Char('{')) {
                brace = j;
                break;
            }
        }
        if (brace < 0) {
            break;
        }
        const QString selectorText = css.mid(i, brace - i).trimmed();
        const int close = findMatchingBrace(css, brace);
        const int blockEnd = close >= 0 ? close : n;
        const QString blockText = css.mid(brace + 1, blockEnd - (brace + 1)).trimmed();
        i = close >= 0 ? close + 1 : n;
        if (selectorText.isEmpty() || blockText.isEmpty()) {
            continue;
        }
        const QStringList tokens = splitSelectorTokens(selectorText);
        QStringList rewritten;
        QStringList seen;
        for (const QString& token : tokens) {
            if (token.trimmed().isEmpty()) {
                continue;
            }
            const QString expanded = rewriteSingleSelector(token);
            const QStringList subTokens = expanded.split(QLatin1Char(','));
            for (const QString& rawSub : subTokens) {
                const QString sub = rawSub.trimmed();
                if (sub.isEmpty()) {
                    continue;
                }
                const QString key = sub.toLower();
                if (seen.contains(key)) {
                    continue;
                }
                seen.append(key);
                rewritten.append(sub);
            }
        }
        if (rewritten.isEmpty()) {
            continue;
        }
        out.append(rewritten.join(QStringLiteral(", ")));
        out.append(QStringLiteral(" { "));
        out.append(blockText);
        out.append(QStringLiteral(" }\n"));
    }
    return out;
}

} // namespace

bool AppearanceSettings::isDefault() const
{
    return fontFamily.trimmed().isEmpty()
        && lineHeight == 0.0
        && pageMarginPx == kFollowThemePageMarginPx
        && customCss.trimmed().isEmpty();
}

AppearanceSettings AppearanceSettings::normalized() const
{
    AppearanceSettings out;
    out.fontFamily = normalizeFontFamily(fontFamily);
    out.lineHeight = normalizeLineHeight(lineHeight);
    out.pageMarginPx = normalizePageMargin(pageMarginPx);
    QString css = customCss;
    css = sanitizeCustomCss(css);
    css = css.trimmed();
    if (css.toUtf8().size() > kCssMaxBytes) {
        css.clear();
    }
    out.customCss = css;
    return out;
}

bool AppearanceSettings::validate(QString* error) const
{
    const QString fontError = fontFamilyError(fontFamily);
    if (!fontError.isEmpty()) {
        setError(error, fontError);
        return false;
    }
    if (!isLineHeightValid(lineHeight)) {
        setError(error,
                 QStringLiteral("行距需为 0（跟随主题）或 %1–%2 之间")
                     .arg(kMinLineHeight, 0, 'g', 3)
                     .arg(kMaxLineHeight, 0, 'g', 3));
        return false;
    }
    if (!isPageMarginValid(pageMarginPx)) {
        setError(error,
                 QStringLiteral("页边距需为 %1（跟随主题）或 %2–%3 像素之间")
                     .arg(kFollowThemePageMarginPx)
                     .arg(kMinPageMarginPx)
                     .arg(kMaxPageMarginPx));
        return false;
    }
    const int cssBytes = customCss.toUtf8().size();
    if (cssBytes > kCssMaxBytes) {
        setError(error,
                 QStringLiteral("自定义 CSS 超过上限（%1 字节 / 64 KiB）")
                     .arg(kCssMaxBytes));
        return false;
    }
    clearError(error);
    return true;
}

QByteArray AppearanceSettings::toJson() const
{
    const AppearanceSettings s = normalized();
    QJsonObject root;
    root.insert(QStringLiteral("format"), kAppearanceFormat);
    root.insert(QStringLiteral("version"), kJsonVersion);
    root.insert(QStringLiteral("fontFamily"), s.fontFamily);
    root.insert(QStringLiteral("lineHeight"), s.lineHeight);
    root.insert(QStringLiteral("pageMarginPx"), s.pageMarginPx);
    root.insert(QStringLiteral("customCss"), s.customCss);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool AppearanceSettings::fromJson(const QByteArray& data, QString* error)
{
    clearError(error);
    if (data.trimmed().isEmpty()) {
        setError(error, QStringLiteral("外观设置内容为空"));
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        setError(error, QStringLiteral("外观设置 JSON 解析失败：%1").arg(parseError.errorString()));
        return false;
    }
    if (!doc.isObject()) {
        setError(error, QStringLiteral("外观设置格式无效：根节点必须为对象"));
        return false;
    }
    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("format"))) {
        const QJsonValue formatValue = root.value(QStringLiteral("format"));
        if (!formatValue.isString() || formatValue.toString() != kAppearanceFormat) {
            setError(error, QStringLiteral("外观设置格式不匹配，期望 %1").arg(kAppearanceFormat));
            return false;
        }
    }
    const QJsonValue versionValue = root.value(QStringLiteral("version"));
    if (!versionValue.isDouble()) {
        setError(error, QStringLiteral("外观设置缺少有效的版本字段"));
        return false;
    }
    const double versionNumber = versionValue.toDouble();
    if (versionNumber != static_cast<double>(kJsonVersion)) {
        setError(error,
                 QStringLiteral("不支持的外观设置版本：%1（仅支持版本 %2）")
                     .arg(QString::number(versionNumber, 'g', 12))
                     .arg(kJsonVersion));
        return false;
    }

    AppearanceSettings loaded;
    const QJsonValue fontValue = root.value(QStringLiteral("fontFamily"));
    if (fontValue.isString()) {
        loaded.fontFamily = fontValue.toString();
    }
    const QJsonValue lineValue = root.value(QStringLiteral("lineHeight"));
    if (lineValue.isDouble()) {
        loaded.lineHeight = lineValue.toDouble();
    }
    const QJsonValue marginValue = root.value(QStringLiteral("pageMarginPx"));
    if (marginValue.isDouble()) {
        const double rawMargin = marginValue.toDouble();
        if (std::isfinite(rawMargin) && std::floor(rawMargin) == rawMargin
            && rawMargin >= static_cast<double>(std::numeric_limits<int>::min())
            && rawMargin <= static_cast<double>(std::numeric_limits<int>::max())) {
            loaded.pageMarginPx = static_cast<int>(rawMargin);
        }
    }
    const QJsonValue cssValue = root.value(QStringLiteral("customCss"));
    if (cssValue.isString()) {
        loaded.customCss = cssValue.toString();
    }
    *this = loaded.normalized();
    clearError(error);
    return true;
}

bool AppearanceSettings::saveToFile(const QString& filePath, QString* error) const
{
    clearError(error);
    if (filePath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("外观设置文件路径为空"));
        return false;
    }
    const QFileInfo info(filePath);
    if (info.exists() && info.isDir()) {
        setError(error, QStringLiteral("外观设置保存失败：目标路径是目录"));
        return false;
    }
    const QString parentDir = info.absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        setError(error, QStringLiteral("无法创建外观设置目录：%1").arg(parentDir));
        return false;
    }
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        setError(error,
                 QStringLiteral("无法写入外观设置文件：%1（%2）").arg(filePath, file.errorString()));
        return false;
    }
    QByteArray bytes = toJson();
    bytes.append('\n');
    if (file.write(bytes) != bytes.size()) {
        const QString reason = file.errorString();
        file.cancelWriting();
        setError(error, QStringLiteral("写入外观设置文件失败：%1（%2）").arg(filePath, reason));
        return false;
    }
    if (!file.commit()) {
        setError(error,
                 QStringLiteral("保存外观设置失败：%1（%2）").arg(filePath, file.errorString()));
        return false;
    }
    clearError(error);
    return true;
}

bool AppearanceSettings::loadFromFile(const QString& filePath, QString* error)
{
    clearError(error);
    if (filePath.trimmed().isEmpty()) {
        setError(error, QStringLiteral("外观设置文件路径为空"));
        return false;
    }
    const QFileInfo info(filePath);
    if (!info.exists()) {
        setError(error, QStringLiteral("外观设置文件不存在：%1").arg(filePath));
        return false;
    }
    if (info.isDir()) {
        setError(error, QStringLiteral("外观设置路径是目录：%1").arg(filePath));
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error,
                 QStringLiteral("无法读取外观设置文件：%1（%2）").arg(filePath, file.errorString()));
        return false;
    }
    if (file.size() > kMaxSettingsFileBytes) {
        setError(error, QStringLiteral("外观设置文件超过大小上限（1 MiB）"));
        return false;
    }
    const QByteArray bytes = file.read(static_cast<qint64>(kMaxSettingsFileBytes) + 1);
    if (file.error() != QFileDevice::NoError) {
        setError(error, QStringLiteral("读取外观设置文件失败：%1").arg(file.errorString()));
        return false;
    }
    if (bytes.size() > kMaxSettingsFileBytes) {
        setError(error, QStringLiteral("外观设置文件超过大小上限（1 MiB）"));
        return false;
    }
    return fromJson(bytes, error);
}

void AppearanceSettings::toSettings(QSettings& settings) const
{
    const AppearanceSettings s = normalized();
    settings.beginGroup(QStringLiteral("appearance"));
    settings.setValue(QStringLiteral("fontFamily"), s.fontFamily);
    settings.setValue(QStringLiteral("lineHeight"), s.lineHeight);
    settings.setValue(QStringLiteral("pageMarginPx"), s.pageMarginPx);
    settings.setValue(QStringLiteral("customCss"), s.customCss);
    settings.endGroup();
}

void AppearanceSettings::fromSettings(QSettings& settings)
{
    AppearanceSettings loaded;
    settings.beginGroup(QStringLiteral("appearance"));
    loaded.fontFamily = settings.value(QStringLiteral("fontFamily")).toString();
    const QVariant lineValue = settings.value(QStringLiteral("lineHeight"));
    if (lineValue.isValid()) {
        bool ok = false;
        const double v = lineValue.toDouble(&ok);
        if (ok) {
            loaded.lineHeight = v;
        }
    }
    const QVariant marginValue = settings.value(QStringLiteral("pageMarginPx"));
    if (marginValue.isValid()) {
        bool ok = false;
        const int v = marginValue.toInt(&ok);
        if (ok) {
            loaded.pageMarginPx = v;
        }
    }
    loaded.customCss = settings.value(QStringLiteral("customCss")).toString();
    settings.endGroup();
    *this = loaded.normalized();
}

bool AppearanceSettings::operator==(const AppearanceSettings& other) const
{
    return fontFamily == other.fontFamily
        && lineHeight == other.lineHeight
        && pageMarginPx == other.pageMarginPx
        && customCss == other.customCss;
}

bool AppearanceSettings::operator!=(const AppearanceSettings& other) const
{
    return !(*this == other);
}

QString sanitizeCustomCss(const QString& css)
{
    const QString clean = stripCssCommentsAndHtmlChars(css);
    const int n = clean.size();
    QString out;
    int i = 0;
    while (i < n) {
        while (i < n && (clean.at(i).isSpace() || clean.at(i) == QLatin1Char(';'))) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        const int start = i;
        bool foundBrace = false;
        const int delim = findTopLevelDelimiter(clean, i, &foundBrace);
        if (!foundBrace) {
            // 顶层语句（如 @import ...;）或未闭合垃圾：整条丢弃
            if (delim >= n) {
                break;
            }
            i = delim + 1;
            continue;
        }
        const QString preludeRaw = clean.mid(start, delim - start).trimmed();
        const int close = findMatchingBrace(clean, delim);
        const int blockEnd = close >= 0 ? close : n;
        const QString block = clean.mid(delim + 1, blockEnd - (delim + 1));
        i = close >= 0 ? close + 1 : n;
        if (preludeRaw.isEmpty()) {
            continue;
        }
        // 所有 @ 规则（含 @import/@font-face/@media 块）整块丢弃
        if (preludeRaw.startsWith(QLatin1Char('@'))) {
            continue;
        }
        if (preludeRaw.contains(QLatin1Char('@')) || preludeRaw.contains(QLatin1Char('\\'))
            || preludeRaw.contains(QLatin1Char('{')) || preludeRaw.contains(QLatin1Char('}'))) {
            continue;
        }
        QString selector = preludeRaw.simplified();
        const QStringList rawTokens = selector.split(QLatin1Char(','));
        QStringList tokens;
        for (const QString& rawToken : rawTokens) {
            const QString token = rawToken.trimmed();
            if (token.isEmpty()) {
                continue;
            }
            bool hasControl = false;
            for (const QChar& c : token) {
                const ushort u = c.unicode();
                if (u < 0x20 || u == 0x7F) {
                    hasControl = true;
                    break;
                }
            }
            if (hasControl) {
                continue;
            }
            tokens.append(token);
        }
        if (tokens.isEmpty()) {
            continue;
        }
        selector = tokens.join(QStringLiteral(", "));
        const QString declarations = sanitizeDeclarationList(block);
        if (declarations.isEmpty()) {
            continue;
        }
        out.append(selector);
        out.append(QStringLiteral(" { "));
        out.append(declarations);
        out.append(QStringLiteral(" }\n"));
    }
    return out.trimmed();
}

QString appearanceCss(const AppearanceSettings& settings, const Theme&)
{
    const AppearanceSettings s = settings.normalized();
    QString css;
    if (!s.fontFamily.isEmpty()) {
        css += QStringLiteral(
                   "body, p, li, td, th, h1, h2, h3, h4, h5, h6 { font-family: %1; }\n")
                   .arg(quoteCssString(s.fontFamily));
    }
    if (s.lineHeight > 0.0) {
        const int percent = qRound(s.lineHeight * 100.0);
        css += QStringLiteral("body, p, li, td, th { line-height: %1%; }\n").arg(percent);
    }
    if (s.pageMarginPx >= AppearanceSettings::kMinPageMarginPx) {
        css += QStringLiteral(
                   "/* 页边距：%1px（Qt 预览请调用 effectivePageMargin() 设置文档边距；HTML 导出由下方 body 规则生效） */\n")
                   .arg(s.pageMarginPx);
        css += QStringLiteral("body { padding: %1px; }\n").arg(s.pageMarginPx);
    }
    if (!s.customCss.isEmpty()) {
        const QString rewritten = rewriteSelectorsForQt(s.customCss);
        if (!rewritten.isEmpty()) {
            css += rewritten;
        }
    }
    return css;
}

int effectivePageMargin(const AppearanceSettings& settings, const Theme&, int themeMargin)
{
    if (settings.pageMarginPx >= AppearanceSettings::kMinPageMarginPx
        && settings.pageMarginPx <= AppearanceSettings::kMaxPageMarginPx) {
        return settings.pageMarginPx;
    }
    if (themeMargin >= 0) {
        return themeMargin;
    }
    return AppearanceSettings::kDefaultThemePageMarginPx;
}

} // namespace qingmo
