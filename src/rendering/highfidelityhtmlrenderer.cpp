// QingMo - 高保真 HTML/CSS 静态渲染组件实现（litehtml + QPainter）
#include "rendering/highfidelityhtmlrenderer.h"

#include <litehtml.h>
#include <litehtml/render_item.h>

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSet>
#include <QTransform>
#include <QUrl>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace qingmo {
namespace {

constexpr int kWildcardImageMaxTiles = 4096;

QString hexColor(const QColor& color)
{
    return color.isValid() ? color.name(QColor::HexRgb) : QStringLiteral("#000000");
}

QColor toQColor(const litehtml::web_color& color)
{
    return QColor(static_cast<int>(color.red), static_cast<int>(color.green),
                  static_cast<int>(color.blue), static_cast<int>(color.alpha));
}

bool hasAnyRadius(const litehtml::border_radiuses& r)
{
    return r.top_left_x > 0 || r.top_left_y > 0 || r.top_right_x > 0 || r.top_right_y > 0
        || r.bottom_right_x > 0 || r.bottom_right_y > 0 || r.bottom_left_x > 0 || r.bottom_left_y > 0;
}

QRectF toRectF(const litehtml::position& pos)
{
    return QRectF(pos.x, pos.y, pos.width, pos.height);
}

/** 构造支持四角不同圆角的 QPainterPath；负半径按 0 处理并限制在矩形一半内。 */
QPainterPath roundedRectPath(const QRectF& rect, const litehtml::border_radiuses& r)
{
    QPainterPath path;
    if (rect.width() <= 0 || rect.height() <= 0) {
        return path;
    }
    const qreal hw = rect.width() / 2.0;
    const qreal hh = rect.height() / 2.0;
    const qreal tlx = qBound<qreal>(0, r.top_left_x, hw);
    const qreal tly = qBound<qreal>(0, r.top_left_y, hh);
    const qreal trx = qBound<qreal>(0, r.top_right_x, hw);
    const qreal tryy = qBound<qreal>(0, r.top_right_y, hh);
    const qreal brx = qBound<qreal>(0, r.bottom_right_x, hw);
    const qreal bry = qBound<qreal>(0, r.bottom_right_y, hh);
    const qreal blx = qBound<qreal>(0, r.bottom_left_x, hw);
    const qreal bly = qBound<qreal>(0, r.bottom_left_y, hh);

    path.moveTo(rect.left() + tlx, rect.top());
    path.lineTo(rect.right() - trx, rect.top());
    if (trx > 0 || tryy > 0) {
        path.arcTo(QRectF(rect.right() - 2 * trx, rect.top(), 2 * trx, 2 * tryy), 90, -90);
    }
    path.lineTo(rect.right(), rect.bottom() - bry);
    if (brx > 0 || bry > 0) {
        path.arcTo(QRectF(rect.right() - 2 * brx, rect.bottom() - 2 * bry, 2 * brx, 2 * bry), 0, -90);
    }
    path.lineTo(rect.left() + blx, rect.bottom());
    if (blx > 0 || bly > 0) {
        path.arcTo(QRectF(rect.left(), rect.bottom() - 2 * bly, 2 * blx, 2 * bly), 270, -90);
    }
    path.lineTo(rect.left(), rect.top() + tly);
    if (tlx > 0 || tly > 0) {
        path.arcTo(QRectF(rect.left(), rect.top(), 2 * tlx, 2 * tly), 180, -90);
    }
    path.closeSubpath();
    return path;
}

QRectF adjustedRect(const litehtml::position& pos, qreal inset)
{
    return QRectF(pos.x + inset, pos.y + inset,
                  qMax<qreal>(0.0, pos.width - 2 * inset),
                  qMax<qreal>(0.0, pos.height - 2 * inset));
}

/** 在 QPainter 上按 background_layer 设置裁剪：clip_box 矩形 + border_box 圆角路径。 */
void applyLayerClip(QPainter* painter, const litehtml::background_layer& layer)
{
    painter->setClipRect(toRectF(layer.clip_box), Qt::IntersectClip);
    if (hasAnyRadius(layer.border_radius)) {
        const QPainterPath clipPath = roundedRectPath(toRectF(layer.border_box), layer.border_radius);
        if (!clipPath.isEmpty()) {
            painter->setClipPath(clipPath, Qt::IntersectClip);
        }
    }
}

// ---------------------------------------------------------------------------
// HTML / CSS 清洗
// ---------------------------------------------------------------------------

QString decodeHtmlEntities(const QString& input)
{
    if (!input.contains(QLatin1Char('&'))) {
        return input;
    }
    QString out;
    out.reserve(input.size());
    int i = 0;
    while (i < input.size()) {
        if (input.at(i) != QLatin1Char('&')) {
            out += input.at(i++);
            continue;
        }
        const int semi = input.indexOf(QLatin1Char(';'), i + 1);
        if (semi < 0 || semi - i > 12) {
            out += input.at(i++);
            continue;
        }
        const QString entity = input.mid(i + 1, semi - i - 1);
        QString replacement;
        bool known = true;
        if (entity.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            uint code = 0;
            if (entity.size() > 1 && (entity.at(1) == QLatin1Char('x') || entity.at(1) == QLatin1Char('X'))) {
                code = entity.mid(2).toUInt(&ok, 16);
            } else {
                code = entity.mid(1).toUInt(&ok, 10);
            }
            if (ok && code > 0 && code <= 0x10FFFF) {
                replacement = QString::fromUcs4(&code, 1);
            } else {
                known = false;
            }
        } else {
            const QString lower = entity.toLower();
            if (lower == QLatin1String("amp")) replacement = QStringLiteral("&");
            else if (lower == QLatin1String("lt")) replacement = QStringLiteral("<");
            else if (lower == QLatin1String("gt")) replacement = QStringLiteral(">");
            else if (lower == QLatin1String("quot")) replacement = QStringLiteral("\"");
            else if (lower == QLatin1String("apos") || lower == QLatin1String("39")) replacement = QStringLiteral("'");
            else if (lower == QLatin1String("nbsp")) replacement = QString(QChar(0x00A0));
            else if (lower == QLatin1String("colon")) replacement = QStringLiteral(":");
            else if (lower == QLatin1String("tab")) replacement = QStringLiteral("\t");
            else if (lower == QLatin1String("newline")) replacement = QStringLiteral("\n");
            else known = false;
        }
        if (known) {
            out += replacement;
            i = semi + 1;
        } else {
            out += input.at(i++);
        }
    }
    return out;
}

QString escapeHtmlAttr(const QString& value)
{
    QString out;
    out.reserve(value.size() + 8);
    for (const QChar c : value) {
        switch (c.unicode()) {
        case '&': out += QStringLiteral("&amp;"); break;
        case '"': out += QStringLiteral("&quot;"); break;
        case '<': out += QStringLiteral("&lt;"); break;
        case '>': out += QStringLiteral("&gt;"); break;
        default: out += c; break;
        }
    }
    return out;
}

/** 去掉控制字符与空白并转小写，用于 URL 协议判定，防止 `java\nscript:` 绕过。 */
QString normalizedUrlForSchemeCheck(const QString& url)
{
    QString out;
    out.reserve(url.size());
    for (const QChar c : url) {
        const ushort u = c.unicode();
        if (u <= 0x20 || u == 0x7F) {
            continue;
        }
        out += c;
    }
    return out.trimmed().toLower();
}

bool hasUnsafeScriptScheme(const QString& url)
{
    const QString n = normalizedUrlForSchemeCheck(url);
    return n.startsWith(QStringLiteral("javascript:")) || n.startsWith(QStringLiteral("vbscript:"))
        || n.startsWith(QStringLiteral("data:"));
}

/** 仅允许相对本地资源路径（拒绝协议、协议相对、绝对路径、盘符与 #/ 开头）。 */
bool isSafeRelativeResourcePath(const QString& raw)
{
    if (raw.isEmpty() || raw.contains(QChar::Null)) {
        return false;
    }
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    const QString n = normalizedUrlForSchemeCheck(trimmed);
    if (n.startsWith(QStringLiteral("//")) || n.startsWith(QLatin1Char('/'))
        || n.startsWith(QLatin1Char('\\')) || n.startsWith(QLatin1Char('#'))) {
        return false;
    }
    const int colon = n.indexOf(QLatin1Char(':'));
    const int slash = n.indexOf(QLatin1Char('/'));
    const int backslash = n.indexOf(QLatin1Char('\\'));
    int sep = slash;
    if (sep < 0) {
        sep = backslash;
    } else if (backslash >= 0 && backslash < sep) {
        sep = backslash;
    }
    if (colon >= 0 && (sep < 0 || colon < sep)) {
        return false;
    }
    return true;
}

bool isSafeLinkHref(const QString& href)
{
    if (href.isEmpty() || href.contains(QChar::Null)) {
        return false;
    }
    return !hasUnsafeScriptScheme(href);
}

/** 仅放行三种内部嵌入图片协议（qingmo-diagram://、qingmo-math://、qingmo-view://），图片只能来自 embeddedImages 映射。 */
bool isSafeEmbeddedResourceUrl(const QString& url)
{
    const QString trimmed = url.trimmed();
    if (trimmed.isEmpty() || trimmed.contains(QChar::Null)) {
        return false;
    }
    const QString n = normalizedUrlForSchemeCheck(trimmed);
    return n.startsWith(QStringLiteral("qingmo-diagram://"))
        || n.startsWith(QStringLiteral("qingmo-math://"))
        || n.startsWith(QStringLiteral("qingmo-view://"));
}

struct ParsedAttribute {
    QString name;
    QString value;
    bool hasValue = false;
};

/** 解析标签内部的属性文本（不含标签名），支持双引号/单引号/无引号与布尔属性。 */
QVector<ParsedAttribute> parseTagAttributes(const QString& attrText)
{
    QVector<ParsedAttribute> attrs;
    int i = 0;
    const int n = attrText.size();
    while (i < n) {
        while (i < n && attrText.at(i).isSpace()) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        if (attrText.at(i) == QLatin1Char('/') || attrText.at(i) == QLatin1Char('>')) {
            ++i;
            continue;
        }
        const int nameStart = i;
        while (i < n && !attrText.at(i).isSpace() && attrText.at(i) != QLatin1Char('=')
               && attrText.at(i) != QLatin1Char('/') && attrText.at(i) != QLatin1Char('>')) {
            ++i;
        }
        if (i == nameStart) {
            ++i;
            continue;
        }
        ParsedAttribute attr;
        attr.name = attrText.mid(nameStart, i - nameStart).toLower();
        while (i < n && attrText.at(i).isSpace()) {
            ++i;
        }
        if (i < n && attrText.at(i) == QLatin1Char('=')) {
            ++i;
            while (i < n && attrText.at(i).isSpace()) {
                ++i;
            }
            attr.hasValue = true;
            if (i < n && (attrText.at(i) == QLatin1Char('"') || attrText.at(i) == QLatin1Char('\''))) {
                const QChar quote = attrText.at(i++);
                const int valueStart = i;
                while (i < n && attrText.at(i) != quote) {
                    ++i;
                }
                attr.value = attrText.mid(valueStart, i - valueStart);
                if (i < n) {
                    ++i;
                }
            } else {
                const int valueStart = i;
                while (i < n && !attrText.at(i).isSpace() && attrText.at(i) != QLatin1Char('>')) {
                    ++i;
                }
                attr.value = attrText.mid(valueStart, i - valueStart);
            }
            attr.value = decodeHtmlEntities(attr.value);
        }
        attrs.append(attr);
    }
    return attrs;
}

/** 从 openTagEnd 之后跳过整个元素（含嵌套同名标签）到匹配的闭合标签之后。 */
int skipElementBlock(const QString& html, int contentStart, const QString& tagName)
{
    const int n = html.size();
    const QString openNeedle = QLatin1Char('<') + tagName;
    const QString closeNeedle = QStringLiteral("</") + tagName;
    int depth = 1;
    int i = contentStart;
    while (i < n && depth > 0) {
        const int nextOpen = html.indexOf(openNeedle, i, Qt::CaseInsensitive);
        const int nextClose = html.indexOf(closeNeedle, i, Qt::CaseInsensitive);
        if (nextClose < 0) {
            return n;
        }
        if (nextOpen >= 0 && nextOpen < nextClose) {
            const int gt = html.indexOf(QLatin1Char('>'), nextOpen);
            if (gt < 0) {
                return n;
            }
            // 仅当标签名后紧跟空白、'/' 或 '>' 时才算同名开始标签
            const QChar after = (nextOpen + openNeedle.size() < n) ? html.at(nextOpen + openNeedle.size()) : QChar('>');
            if (after.isSpace() || after == QLatin1Char('>') || after == QLatin1Char('/')) {
                ++depth;
            }
            i = gt + 1;
        } else {
            const int gt = html.indexOf(QLatin1Char('>'), nextClose);
            if (gt < 0) {
                return n;
            }
            --depth;
            i = gt + 1;
        }
    }
    return i;
}

void noteBlocked(QStringList* blocked, const QString& item)
{
    if (!blocked) {
        return;
    }
    if (!blocked->contains(item)) {
        blocked->append(item);
    }
}

} // namespace

QString HighFidelityHtmlRenderer::sanitizeCss(const QString& css, QStringList* blocked)
{
    if (css.isEmpty()) {
        return css;
    }
    QString out = css;

    // 1. 移除 @import 规则（外链/本地 CSS 均不允许在渲染阶段加载）。
    static const QRegularExpression importRe(
        QStringLiteral("@import\\b[^;{}]*;?"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    if (out.contains(QLatin1Char('@'))) {
        QRegularExpressionMatchIterator it = importRe.globalMatch(out);
        bool any = false;
        QString cleaned;
        int last = 0;
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            cleaned += out.mid(last, m.capturedStart() - last);
            last = m.capturedEnd();
            any = true;
        }
        if (any) {
            cleaned += out.mid(last);
            out = cleaned;
            noteBlocked(blocked, QStringLiteral("css:@import"));
        }
    }

    // 2. 中和危险表达式/协议。
    struct DangerousPattern {
        const char* pattern;
        const char* note;
    };
    static const DangerousPattern kDangerous[] = {
        {"expression\\s*\\(", "css:expression()"},
        {"-moz-binding\\s*:", "css:-moz-binding"},
        {"behavior\\s*:", "css:behavior"},
        {"javascript\\s*:", "css:javascript:"},
        {"vbscript\\s*:", "css:vbscript:"},
    };
    for (const auto& d : kDangerous) {
        const QRegularExpression re(QString::fromLatin1(d.pattern), QRegularExpression::CaseInsensitiveOption);
        if (re.match(out).hasMatch()) {
            out.replace(re, QStringLiteral("blocked()"));
            noteBlocked(blocked, QString::fromLatin1(d.note));
        }
    }

    // 3. 逐个处理 url(...)：远程/协议/data/svg 一律替换为空 url，记录拒绝；本地相对路径交由容器二次校验。
    static const QRegularExpression urlRe(
        QStringLiteral("url\\s*\\(\\s*(?:\"([^\"]*)\"|'([^']*)'|([^)]*))\\s*\\)"),
        QRegularExpression::CaseInsensitiveOption);
    QString urlCleaned;
    int last = 0;
    bool urlChanged = false;
    QRegularExpressionMatchIterator it = urlRe.globalMatch(out);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        QString url = m.captured(1);
        if (url.isNull()) {
            url = m.captured(2);
        }
        if (url.isNull()) {
            url = m.captured(3);
        }
        url = url.trimmed();
        if ((url.startsWith(QLatin1Char('"')) && url.endsWith(QLatin1Char('"')))
            || (url.startsWith(QLatin1Char('\'')) && url.endsWith(QLatin1Char('\'')))) {
            url = url.mid(1, url.size() - 2);
        }
        if (!isSafeRelativeResourcePath(url)) {
            if (urlCleaned.isEmpty() && last == 0) {
                urlCleaned.reserve(out.size());
            }
            urlCleaned += out.mid(last, m.capturedStart() - last);
            urlCleaned += QStringLiteral("url(\"\")");
            last = m.capturedEnd();
            urlChanged = true;
            noteBlocked(blocked, QStringLiteral("css:url(远程或危险资源)"));
        } else if (url.contains(QLatin1String(".svg"), Qt::CaseInsensitive)) {
            if (urlCleaned.isEmpty() && last == 0) {
                urlCleaned.reserve(out.size());
            }
            urlCleaned += out.mid(last, m.capturedStart() - last);
            urlCleaned += QStringLiteral("url(\"\")");
            last = m.capturedEnd();
            urlChanged = true;
            noteBlocked(blocked, QStringLiteral("css:url(svg)"));
        }
    }
    if (urlChanged) {
        urlCleaned += out.mid(last);
        out = urlCleaned;
    }
    return out;
}

QString HighFidelityHtmlRenderer::sanitizeHtml(const QString& html, QStringList* blocked)
{
    if (html.isEmpty()) {
        return html;
    }
    static const QSet<QString> kDropWithContent = {
        QStringLiteral("iframe"), QStringLiteral("frameset"),
        QStringLiteral("object"), QStringLiteral("applet"),
        QStringLiteral("noscript"), QStringLiteral("template"), QStringLiteral("svg"),
        QStringLiteral("math"), QStringLiteral("canvas")
    };
    static const QSet<QString> kDropTagOnly = {
        QStringLiteral("form"), QStringLiteral("input"), QStringLiteral("button"),
        QStringLiteral("select"), QStringLiteral("option"), QStringLiteral("optgroup"),
        QStringLiteral("textarea"), QStringLiteral("link"), QStringLiteral("base"),
        QStringLiteral("meta"), QStringLiteral("source"), QStringLiteral("track"),
        QStringLiteral("param"), QStringLiteral("audio"), QStringLiteral("video"),
        QStringLiteral("embed"), QStringLiteral("frame")
    };
    static const QSet<QString> kStrippedAttrs = {
        QStringLiteral("srcdoc"), QStringLiteral("formaction"), QStringLiteral("action"),
        QStringLiteral("ping"), QStringLiteral("autoplay"), QStringLiteral("autofocus"),
        QStringLiteral("controls"), QStringLiteral("loop"), QStringLiteral("srcset"),
        QStringLiteral("nonce"), QStringLiteral("integrity"), QStringLiteral("crossorigin")
    };

    QString out;
    out.reserve(html.size());
    const int n = html.size();
    int i = 0;
    while (i < n) {
        const int lt = html.indexOf(QLatin1Char('<'), i);
        if (lt < 0) {
            out += html.mid(i);
            break;
        }
        out += html.mid(i, lt - i);
        if (lt + 3 < n && html.midRef(lt, 4) == QLatin1String("<!--")) {
            const int end = html.indexOf(QStringLiteral("-->"), lt + 4);
            if (end < 0) {
                noteBlocked(blocked, QStringLiteral("html:unclosed-comment"));
                break;
            }
            // 注释内容不参与渲染，直接丢弃。
            i = end + 3;
            continue;
        }
        if (lt + 2 <= n && html.midRef(lt, 2) == QLatin1String("<?")) {
            const int gt = html.indexOf(QLatin1Char('>'), lt + 2);
            i = (gt < 0) ? n : gt + 1;
            noteBlocked(blocked, QStringLiteral("html:processing-instruction"));
            continue;
        }
        if (lt + 9 <= n && html.midRef(lt, 9).compare(QLatin1String("<!doctype"), Qt::CaseInsensitive) == 0) {
            const int gt = html.indexOf(QLatin1Char('>'), lt + 2);
            if (gt < 0) {
                i = n;
            } else {
                out += html.mid(lt, gt + 1 - lt);
                i = gt + 1;
            }
            continue;
        }
        if (lt + 1 >= n) {
            out += QLatin1Char('<');
            break;
        }

        const bool closing = html.at(lt + 1) == QLatin1Char('/');
        int p = lt + (closing ? 2 : 1);
        const int nameStart = p;
        while (p < n && (html.at(p).isLetterOrNumber() || html.at(p) == QLatin1Char('-')
                         || html.at(p) == QLatin1Char('_') || html.at(p) == QLatin1Char(':'))) {
            ++p;
        }
        if (p == nameStart) {
            out += QLatin1Char('<');
            i = lt + 1;
            continue;
        }
        const QString tagName = html.mid(nameStart, p - nameStart).toLower();
        int q = p;
        QChar quote;
        while (q < n) {
            const QChar c = html.at(q);
            if (!quote.isNull()) {
                if (c == quote) {
                    quote = QChar();
                }
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = c;
            } else if (c == QLatin1Char('>')) {
                break;
            }
            ++q;
        }
        if (q >= n) {
            // 未闭合标签，丢弃剩余部分避免解析歧义。
            noteBlocked(blocked, QStringLiteral("html:unclosed-tag"));
            break;
        }
        const QString inner = html.mid(p, q - p);
        i = q + 1;

        if (!closing && tagName == QLatin1String("script")) {
            noteBlocked(blocked, QStringLiteral("html:script"));
            i = skipElementBlock(html, i, tagName);
            continue;
        }
        if (!closing && tagName == QLatin1String("style")) {
            const int closePos = html.indexOf(QStringLiteral("</style"), i, Qt::CaseInsensitive);
            QString cssText;
            if (closePos < 0) {
                cssText = html.mid(i);
                i = n;
            } else {
                cssText = html.mid(i, closePos - i);
                const int closeGt = html.indexOf(QLatin1Char('>'), closePos);
                i = (closeGt < 0) ? n : closeGt + 1;
            }
            QString mediaAttr;
            const QVector<ParsedAttribute> attrs = parseTagAttributes(inner);
            for (const ParsedAttribute& a : attrs) {
                if (a.name == QLatin1String("media") && a.hasValue) {
                    mediaAttr = a.value;
                    break;
                }
            }
            const QString safeCss = sanitizeCss(cssText, blocked);
            out += QStringLiteral("<style");
            if (!mediaAttr.isEmpty()) {
                out += QStringLiteral(" media=\"") + escapeHtmlAttr(mediaAttr) + QLatin1Char('"');
            }
            out += QLatin1Char('>') + safeCss + QStringLiteral("</style>");
            continue;
        }
        if (kDropWithContent.contains(tagName)) {
            if (closing) {
                continue;
            }
            noteBlocked(blocked, QStringLiteral("html:") + tagName);
            i = skipElementBlock(html, i, tagName);
            if (tagName != QLatin1String("noscript") && tagName != QLatin1String("template")) {
                // 不静默消失：对被拦截的嵌入/矢量内容给出明确占位提示
                out += QStringLiteral("<span class=\"qingmo-blocked\">[已拦截不安全的嵌入内容]</span>");
            }
            continue;
        }
        if (kDropTagOnly.contains(tagName)) {
            if (!closing && tagName == QLatin1String("input")) {
                // 任务列表复选框：安全转换为静态 Unicode 符号，不保留任何表单元素或事件。
                const QVector<ParsedAttribute> attrs = parseTagAttributes(inner);
                bool isCheckbox = false;
                bool checked = false;
                for (const ParsedAttribute& a : attrs) {
                    if (a.name == QLatin1String("type") && a.value.compare(QLatin1String("checkbox"), Qt::CaseInsensitive) == 0) {
                        isCheckbox = true;
                    } else if (a.name == QLatin1String("checked")) {
                        checked = !a.hasValue || a.value.compare(QLatin1String("false"), Qt::CaseInsensitive) != 0;
                    }
                }
                if (isCheckbox) {
                    out += checked ? QStringLiteral("<span class=\"qingmo-checkbox\">&#9745;</span>")
                                   : QStringLiteral("<span class=\"qingmo-checkbox\">&#9744;</span>");
                    continue;
                }
            }
            if (!closing) {
                if (tagName == QLatin1String("link")) {
                    noteBlocked(blocked, QStringLiteral("html:link/external-css"));
                } else if (tagName == QLatin1String("form") || tagName == QLatin1String("input")
                           || tagName == QLatin1String("button") || tagName == QLatin1String("select")
                           || tagName == QLatin1String("textarea")) {
                    noteBlocked(blocked, QStringLiteral("html:form-control"));
                } else {
                    noteBlocked(blocked, QStringLiteral("html:") + tagName);
                }
            }
            continue;
        }
        if (closing) {
            out += QStringLiteral("</") + tagName + QLatin1Char('>');
            continue;
        }

        const QVector<ParsedAttribute> attrs = parseTagAttributes(inner);
        QString rebuilt = QLatin1Char('<') + tagName;
        for (const ParsedAttribute& rawAttr : attrs) {
            const QString& name = rawAttr.name;
            if (name.isEmpty()) {
                continue;
            }
            if (name.startsWith(QLatin1String("on")) && name.size() > 2) {
                noteBlocked(blocked, QStringLiteral("html:event-handler:") + name);
                continue;
            }
            if (kStrippedAttrs.contains(name)) {
                noteBlocked(blocked, QStringLiteral("html:attr:") + name);
                continue;
            }
            QString value = rawAttr.value;
            bool keep = true;
            bool hasValue = rawAttr.hasValue;
            if (name == QLatin1String("style")) {
                value = sanitizeCss(value, blocked);
                if (value.trimmed().isEmpty()) {
                    keep = false;
                }
            } else if (name == QLatin1String("href") || name == QLatin1String("xlink:href")) {
                if (!isSafeLinkHref(value)) {
                    noteBlocked(blocked, QStringLiteral("html:javascript-url"));
                    keep = false;
                }
            } else if (name == QLatin1String("src") || name == QLatin1String("data")
                       || name == QLatin1String("poster") || name == QLatin1String("background")) {
                if (isSafeEmbeddedResourceUrl(value)) {
                    // 内部图表/公式/预览图片：仅在渲染时从 embeddedImages 映射取图，不接受外部资源。
                } else if (!isSafeRelativeResourcePath(value)) {
                    noteBlocked(blocked, QStringLiteral("html:remote-or-unsafe-resource"));
                    keep = false;
                } else if (value.contains(QLatin1String(".svg"), Qt::CaseInsensitive)) {
                    noteBlocked(blocked, QStringLiteral("html:svg-resource"));
                    keep = false;
                }
            }
            if (!keep) {
                continue;
            }
            rebuilt += QLatin1Char(' ') + name;
            if (hasValue) {
                rebuilt += QStringLiteral("=\"") + escapeHtmlAttr(value) + QLatin1Char('"');
            }
        }
        rebuilt += QLatin1Char('>');
        out += rebuilt;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Qt / litehtml 渲染容器
// ---------------------------------------------------------------------------

namespace {

struct FontEntry {
    FontEntry() : metrics(QFont()) {}
    QFont font;
    QFontMetricsF metrics;
    litehtml::font_description descr;
    qreal ascent = 0;
    qreal descent = 0;
    qreal height = 0;
    qreal letterSpacing = 0;
};

QStringList splitCssFamilies(const QString& familyList)
{
    QStringList result;
    const QStringList parts = familyList.split(QLatin1Char(','));
    for (QString part : parts) {
        part = part.trimmed();
        if (part.size() >= 2
            && ((part.startsWith(QLatin1Char('"')) && part.endsWith(QLatin1Char('"')))
                || (part.startsWith(QLatin1Char('\'')) && part.endsWith(QLatin1Char('\''))))) {
            part = part.mid(1, part.size() - 2);
        }
        if (!part.isEmpty()) {
            result.append(part);
        }
    }
    return result;
}

QStringList resolveFontFamilies(const QString& cssFamilies)
{
    static const QStringList kSansFallback = {
        QStringLiteral("Noto Sans CJK SC"), QStringLiteral("Noto Sans SC"),
        QStringLiteral("Source Han Sans SC"), QStringLiteral("Microsoft YaHei"),
        QStringLiteral("PingFang SC"), QStringLiteral("WenQuanYi Micro Hei"),
        QStringLiteral("DejaVu Sans"), QStringLiteral("Liberation Sans")
    };
    static const QStringList kSerifFallback = {
        QStringLiteral("Noto Serif CJK SC"), QStringLiteral("Source Han Serif SC"),
        QStringLiteral("DejaVu Serif"), QStringLiteral("Liberation Serif"),
        QStringLiteral("Times New Roman")
    };
    static const QStringList kMonoFallback = {
        QStringLiteral("JetBrains Mono"), QStringLiteral("DejaVu Sans Mono"),
        QStringLiteral("Liberation Mono"), QStringLiteral("Noto Sans Mono"),
        QStringLiteral("Cascadia Code"), QStringLiteral("Consolas")
    };
    QStringList families;
    for (const QString& token : splitCssFamilies(cssFamilies)) {
        const QString lower = token.toLower();
        if (lower == QLatin1String("monospace") || lower == QLatin1String("ui-monospace")) {
            families += kMonoFallback;
        } else if (lower == QLatin1String("serif")) {
            families += kSerifFallback;
        } else if (lower == QLatin1String("sans-serif") || lower == QLatin1String("system-ui")) {
            families += kSansFallback;
        } else if (lower == QLatin1String("cursive") || lower == QLatin1String("fantasy")) {
            families += kSansFallback;
        } else {
            families.append(token);
        }
    }
    if (families.isEmpty()) {
        families = kSansFallback;
    }
    return families;
}

bool isPathInsideDirectory(const QString& canonicalBase, const QString& canonicalPath)
{
    if (canonicalBase.isEmpty() || canonicalPath.isEmpty()) {
        return false;
    }
    const QString base = QDir::cleanPath(canonicalBase);
    const QString path = QDir::cleanPath(canonicalPath);
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    QString prefix = base;
    if (!prefix.endsWith(QLatin1Char('/'))) {
        prefix += QLatin1Char('/');
    }
    return path.size() > prefix.size() && path.startsWith(prefix, cs);
}

bool isAllowedRasterSuffix(const QString& path)
{
    static const QSet<QString> kSuffixes = {
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("webp")
    };
    return kSuffixes.contains(QFileInfo(path).suffix().toLower());
}

bool isAllowedRasterFormat(const QString& format)
{
    static const QSet<QString> kFormats = {
        QStringLiteral("png"), QStringLiteral("jpeg"), QStringLiteral("jpg"),
        QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("webp")
    };
    return kFormats.contains(format.toLower());
}

bool isWithinImageLimits(const QSize& size, const HighFidelityRenderOptions& options)
{
    if (!size.isValid() || size.isEmpty()) {
        return false;
    }
    if (size.width() > options.maxImageEdge || size.height() > options.maxImageEdge) {
        return false;
    }
    const qint64 pixels = static_cast<qint64>(size.width()) * size.height();
    return pixels > 0 && pixels <= options.maxImagePixels;
}

/** 对 premultiplied ARGB32 图像做两遍盒式模糊，用于近似 CSS box-shadow 的高斯模糊。 */
void boxBlurArgb32(QImage& image, int radius)
{
    if (radius <= 0 || image.isNull()) {
        return;
    }
    if (image.format() != QImage::Format_ARGB32_Premultiplied) {
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    const int w = image.width();
    const int h = image.height();
    if (w <= 0 || h <= 0) {
        return;
    }
    const int r = qBound(1, radius, qMax(1, qMax(w, h)));
    std::vector<int> prefix(static_cast<size_t>(qMax(w, h) + 1) * 4);

    auto blurPass = [&](bool horizontal) {
        const int outer = horizontal ? h : w;
        const int inner = horizontal ? w : h;
        for (int o = 0; o < outer; ++o) {
            for (int c = 0; c < 4; ++c) {
                prefix[0 * 4 + c] = 0;
            }
            for (int p = 0; p < inner; ++p) {
                const int x = horizontal ? p : o;
                const int y = horizontal ? o : p;
                const uchar* src = image.constScanLine(y) + x * 4;
                for (int c = 0; c < 4; ++c) {
                    prefix[static_cast<size_t>((p + 1) * 4 + c)] =
                        prefix[static_cast<size_t>(p * 4 + c)] + src[c];
                }
            }
            for (int p = 0; p < inner; ++p) {
                const int lo = qBound(0, p - r, inner - 1);
                const int hi = qBound(0, p + r, inner - 1);
                const int count = hi - lo + 1;
                const int sumBase = lo * 4;
                const int sumEnd = (hi + 1) * 4;
                const int x = horizontal ? p : o;
                const int y = horizontal ? o : p;
                uchar* dst = image.scanLine(y) + x * 4;
                for (int c = 0; c < 4; ++c) {
                    const int sum = prefix[static_cast<size_t>(sumEnd + c)]
                                  - prefix[static_cast<size_t>(sumBase + c)];
                    dst[c] = static_cast<uchar>(qBound(0, sum / count, 255));
                }
            }
        }
    };
    blurPass(true);
    blurPass(false);
}

class HtmlContainer final : public litehtml::document_container {
public:
    HtmlContainer(const HighFidelityRenderOptions& options, QStringList* blocked)
        : options_(options)
        , blocked_(blocked)
        , defaultFontName_(options.fontFamily.toStdString())
    {
        if (defaultFontName_.empty()) {
            defaultFontName_ = "Noto Sans CJK SC";
        }
        baseCanonical_ = options_.baseDir.isEmpty()
            ? QString()
            : QDir(options_.baseDir).canonicalPath();
        if (baseCanonical_.isEmpty() && !options_.baseDir.isEmpty()) {
            baseCanonical_ = QDir::cleanPath(QFileInfo(options_.baseDir).absoluteFilePath());
        }
    }

    ~HtmlContainer() override
    {
        for (FontEntry* entry : fonts_) {
            delete entry;
        }
        fonts_.clear();
    }

    int loadedImageCount() const { return images_.size(); }

    bool isImageAvailable(const QString& src) const
    {
        if (!src.isEmpty()) {
            const QString trimmed = src.trimmed();
            if (isSafeEmbeddedResourceUrl(trimmed)) {
                const QString key = QStringLiteral("embedded:") + trimmed;
                if (images_.contains(key)) {
                    return true;
                }
                const QImage image = options_.embeddedImages.value(trimmed);
                return !image.isNull() && isWithinImageLimits(image.size(), options_);
            }
            QString reason;
            const QString canonical = resolveSafeImagePath(src, QString(), &reason);
            if (!canonical.isEmpty() && images_.contains(canonical)) {
                return true;
            }
        }
        return false;
    }

    void setActivePainter(QPainter* painter) { activePainter_ = painter; }

    // ---- 字体与文本 ----
    litehtml::uint_ptr create_font(const litehtml::font_description& descr,
                                   const litehtml::document*,
                                   litehtml::font_metrics* fm) override
    {
        auto* entry = new FontEntry();
        entry->descr = descr;
        QStringList families = resolveFontFamilies(QString::fromUtf8(descr.family.c_str()));
        const QStringList fallback = resolveFontFamilies(options_.fontFamily);
        for (const QString& f : fallback) {
            if (!families.contains(f)) {
                families.append(f);
            }
        }
        entry->font.setFamilies(families);
        entry->font.setPixelSize(qMax(1, qRound(descr.size)));
        if (descr.style == litehtml::font_style_italic) {
            entry->font.setItalic(true);
        }
        if (descr.weight >= 700) {
            entry->font.setWeight(QFont::Bold);
        } else if (descr.weight >= 600) {
            entry->font.setWeight(QFont::DemiBold);
        } else if (descr.weight > 0 && descr.weight <= 300) {
            entry->font.setWeight(QFont::Light);
        } else {
            entry->font.setWeight(QFont::Normal);
        }
        entry->metrics = QFontMetricsF(entry->font);
        entry->ascent = entry->metrics.ascent();
        entry->descent = entry->metrics.descent();
        entry->height = qMax(entry->metrics.height(), entry->ascent + entry->descent);
        entry->letterSpacing = descr.letter_spacing;
        if (fm) {
            fm->font_size = descr.size;
            fm->ascent = static_cast<litehtml::pixel_t>(entry->ascent);
            fm->descent = static_cast<litehtml::pixel_t>(entry->descent);
            fm->height = static_cast<litehtml::pixel_t>(entry->height);
            fm->x_height = static_cast<litehtml::pixel_t>(entry->metrics.xHeight());
            fm->ch_width = static_cast<litehtml::pixel_t>(
                entry->metrics.horizontalAdvance(QStringLiteral("0")));
            fm->draw_spaces = true;
            fm->sub_shift = static_cast<litehtml::pixel_t>(descr.size / 5.0);
            fm->super_shift = static_cast<litehtml::pixel_t>(descr.size / 3.0);
        }
        const litehtml::uint_ptr handle = reinterpret_cast<litehtml::uint_ptr>(entry);
        fonts_.insert(handle, entry);
        return handle;
    }

    void delete_font(litehtml::uint_ptr hFont) override
    {
        FontEntry* entry = reinterpret_cast<FontEntry*>(hFont);
        if (fonts_.remove(hFont) > 0) {
            delete entry;
        }
    }

    litehtml::pixel_t text_width(const char* text, litehtml::uint_ptr hFont) override
    {
        FontEntry* entry = reinterpret_cast<FontEntry*>(hFont);
        if (!entry || !text) {
            return 0;
        }
        const QString str = QString::fromUtf8(text);
        if (entry->letterSpacing == 0 || str.isEmpty()) {
            return static_cast<litehtml::pixel_t>(entry->metrics.horizontalAdvance(str));
        }
        qreal width = 0;
        const int count = str.toUcs4().size();
        for (int i = 0; i < str.size();) {
            int len = 1;
            if (str.at(i).isHighSurrogate() && i + 1 < str.size() && str.at(i + 1).isLowSurrogate()) {
                len = 2;
            }
            width += entry->metrics.horizontalAdvance(str.mid(i, len));
            i += len;
        }
        width += entry->letterSpacing * count;
        return static_cast<litehtml::pixel_t>(width);
    }

    void draw_text(litehtml::uint_ptr hdc, const char* text, litehtml::uint_ptr hFont,
                   litehtml::web_color color, const litehtml::position& pos) override
    {
        QPainter* painter = painterFrom(hdc);
        FontEntry* entry = reinterpret_cast<FontEntry*>(hFont);
        if (!painter || !entry || !text || !*text) {
            return;
        }
        const QString str = QString::fromUtf8(text);
        if (str.isEmpty()) {
            return;
        }
        painter->save();
        const QColor textColor = toQColor(color);
        painter->setFont(entry->font);
        painter->setPen(textColor);
        const qreal baseline = pos.y + (pos.height > 0 ? (pos.height - entry->descent) : entry->ascent);
        const qreal startX = pos.x;
        if (entry->letterSpacing == 0) {
            painter->drawText(QPointF(startX, baseline), str);
        } else {
            qreal x = startX;
            for (int i = 0; i < str.size();) {
                int len = 1;
                if (str.at(i).isHighSurrogate() && i + 1 < str.size() && str.at(i + 1).isLowSurrogate()) {
                    len = 2;
                }
                const QString ch = str.mid(i, len);
                painter->drawText(QPointF(x, baseline), ch);
                x += entry->metrics.horizontalAdvance(ch) + entry->letterSpacing;
                i += len;
            }
        }
        // 文本装饰：下划线/删除线/上划线。
        const int lineFlags = entry->descr.decoration_line;
        if (lineFlags != litehtml::text_decoration_line_none) {
            const qreal thickness = entry->descr.decoration_thickness.is_predefined()
                ? qMax<qreal>(1.0, entry->descr.size / 14.0)
                : qMax<qreal>(0.5, entry->descr.decoration_thickness.val());
            QColor decoColor = entry->descr.decoration_color.is_current_color
                ? textColor : toQColor(entry->descr.decoration_color);
            if (!decoColor.isValid()) {
                decoColor = textColor;
            }
            Qt::PenStyle style = Qt::SolidLine;
            switch (entry->descr.decoration_style) {
            case litehtml::text_decoration_style_dotted: style = Qt::DotLine; break;
            case litehtml::text_decoration_style_dashed: style = Qt::DashLine; break;
            default: style = Qt::SolidLine; break;
            }
            QPen pen(decoColor, thickness, style);
            painter->setPen(pen);
            const qreal decoWidth = text_width(text, hFont);
            if (lineFlags & litehtml::text_decoration_line_underline) {
                const qreal y = baseline + qMax<qreal>(1.0, entry->descent * 0.35);
                painter->drawLine(QPointF(startX, y), QPointF(startX + decoWidth, y));
            }
            if (lineFlags & litehtml::text_decoration_line_line_through) {
                const qreal y = baseline - entry->metrics.xHeight() * 0.5;
                painter->drawLine(QPointF(startX, y), QPointF(startX + decoWidth, y));
            }
            if (lineFlags & litehtml::text_decoration_line_overline) {
                const qreal y = baseline - entry->ascent + thickness;
                painter->drawLine(QPointF(startX, y), QPointF(startX + decoWidth, y));
            }
        }
        painter->restore();
    }

    litehtml::pixel_t pt_to_px(float pt) const override
    {
        return static_cast<litehtml::pixel_t>(pt * 96.0f / 72.0f);
    }

    litehtml::pixel_t get_default_font_size() const override
    {
        return static_cast<litehtml::pixel_t>(options_.fontSizePx);
    }

    const char* get_default_font_name() const override
    {
        return defaultFontName_.c_str();
    }

    void transform_text(litehtml::string& text, litehtml::text_transform tt) override
    {
        if (text.empty()) {
            return;
        }
        QString s = QString::fromUtf8(text.c_str());
        switch (tt) {
        case litehtml::text_transform_uppercase:
            s = s.toUpper();
            break;
        case litehtml::text_transform_lowercase:
            s = s.toLower();
            break;
        case litehtml::text_transform_capitalize: {
            bool wordStart = true;
            for (int i = 0; i < s.size(); ++i) {
                if (s.at(i).isLetter()) {
                    if (wordStart) {
                        s[i] = s.at(i).toUpper();
                        wordStart = false;
                    }
                } else if (s.at(i).isSpace()) {
                    wordStart = true;
                }
            }
            break;
        }
        default:
            break;
        }
        const QByteArray utf8 = s.toUtf8();
        text.assign(utf8.constData(), static_cast<size_t>(utf8.size()));
    }

    void split_text(const char* text, const std::function<void(const char*)>& on_word,
                    const std::function<void(const char*)>& on_space) override
    {
        if (!text) {
            return;
        }
        const QString str = QString::fromUtf8(text);
        QString current;
        auto flushWord = [&]() {
            if (!current.isEmpty()) {
                const QByteArray utf8 = current.toUtf8();
                on_word(utf8.constData());
                current.clear();
            }
        };
        for (int i = 0; i < str.size();) {
            int len = 1;
            if (str.at(i).isHighSurrogate() && i + 1 < str.size() && str.at(i + 1).isLowSurrogate()) {
                len = 2;
            }
            const QString part = str.mid(i, len);
            const uint cp = part.toUcs4().isEmpty() ? 0 : part.toUcs4().constFirst();
            i += len;
            const bool isSpace = cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == '\v';
            const bool isCjk = (cp >= 0x2E80 && cp <= 0x2FFF)
                || (cp >= 0x3000 && cp <= 0x303F)
                || (cp >= 0x3040 && cp <= 0x30FF)
                || (cp >= 0x3400 && cp <= 0x4DBF)
                || (cp >= 0x4E00 && cp <= 0x9FFF)
                || (cp >= 0xF900 && cp <= 0xFAFF)
                || (cp >= 0xFF00 && cp <= 0xFFEF)
                || (cp >= 0x20000 && cp <= 0x2FA1F);
            if (isSpace) {
                flushWord();
                const QByteArray utf8 = part.toUtf8();
                on_space(utf8.constData());
            } else if (isCjk) {
                flushWord();
                const QByteArray utf8 = part.toUtf8();
                on_word(utf8.constData());
            } else {
                current += part;
            }
        }
        flushWord();
    }

    // ---- 列表标记 ----
    void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker& marker) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter) {
            return;
        }
        const QRectF box = toRectF(marker.pos);
        painter->save();
        if (!marker.image.empty()) {
            const QImage image = loadImage(QString::fromUtf8(marker.image.c_str()),
                                           marker.baseurl ? QString::fromUtf8(marker.baseurl) : QString());
            if (!image.isNull()) {
                painter->drawImage(box, image);
                painter->restore();
                return;
            }
        }
        const QColor color = toQColor(marker.color);
        painter->setRenderHint(QPainter::Antialiasing, true);
        switch (marker.marker_type) {
        case litehtml::list_style_type_circle: {
            const qreal d = qMax<qreal>(3.0, qMin(box.width(), box.height()));
            QPen pen(color, qMax<qreal>(1.0, d / 6.0));
            painter->setPen(pen);
            painter->setBrush(Qt::NoBrush);
            painter->drawEllipse(QRectF(box.left(), box.top(), d, d));
            break;
        }
        case litehtml::list_style_type_square: {
            const qreal d = qMax<qreal>(3.0, qMin(box.width(), box.height()));
            painter->setPen(Qt::NoPen);
            painter->setBrush(color);
            painter->drawRect(QRectF(box.left(), box.top(), d, d));
            break;
        }
        case litehtml::list_style_type_disc:
        default: {
            const qreal d = qMax<qreal>(3.0, qMin(box.width(), box.height()));
            painter->setPen(Qt::NoPen);
            painter->setBrush(color);
            painter->drawEllipse(QRectF(box.left(), box.top(), d, d));
            break;
        }
        }
        painter->restore();
    }

    // ---- 图片加载（严格本地安全边界） ----
    void load_image(const char* src, const char* baseurl, bool) override
    {
        loadImage(QString::fromUtf8(src ? src : ""), QString::fromUtf8(baseurl ? baseurl : ""));
    }

    void get_image_size(const char* src, const char* baseurl, litehtml::size& sz) override
    {
        const QImage image = loadImage(QString::fromUtf8(src ? src : ""),
                                       QString::fromUtf8(baseurl ? baseurl : ""));
        const qreal dpr = image.devicePixelRatio() > 0.0 ? image.devicePixelRatio() : 1.0;
        sz.width = qRound(image.width() / dpr);
        sz.height = qRound(image.height() / dpr);
    }

    void draw_image(litehtml::uint_ptr hdc, const litehtml::background_layer& layer,
                    const std::string& url, const std::string& base_url) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter) {
            return;
        }
        const QImage image = loadImage(QString::fromUtf8(url.c_str()), QString::fromUtf8(base_url.c_str()));
        if (image.isNull()) {
            return;
        }
        const QRectF target = toRectF(layer.origin_box.width > 0 && layer.origin_box.height > 0
                                          ? layer.origin_box : layer.border_box);
        const QRectF bounds = toRectF(layer.border_box);
        if (target.width() <= 0 || target.height() <= 0) {
            return;
        }
        painter->save();
        applyLayerClip(painter, layer);
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (layer.repeat == litehtml::background_repeat_no_repeat) {
            painter->drawImage(target, image);
        } else {
            const bool repeatX = layer.repeat != litehtml::background_repeat_repeat_y;
            const bool repeatY = layer.repeat != litehtml::background_repeat_repeat_x;
            const qreal stepX = repeatX ? target.width() : bounds.width() + 1;
            const qreal stepY = repeatY ? target.height() : bounds.height() + 1;
            int tiles = 0;
            for (qreal y = target.y(); y < bounds.bottom() || (y == target.y() && !repeatY); y += qMax<qreal>(1.0, stepY)) {
                for (qreal x = target.x(); x < bounds.right() || (x == target.x() && !repeatX); x += qMax<qreal>(1.0, stepX)) {
                    painter->drawImage(QRectF(x, y, target.width(), target.height()), image);
                    if (++tiles >= kWildcardImageMaxTiles) {
                        break;
                    }
                }
                if (tiles >= kWildcardImageMaxTiles) {
                    break;
                }
                if (!repeatY) {
                    break;
                }
            }
        }
        painter->restore();
    }

    // ---- 背景/边框/阴影 ----
    void draw_solid_fill(litehtml::uint_ptr hdc, const litehtml::background_layer& layer,
                         const litehtml::web_color& color) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter || color.alpha == 0) {
            return;
        }
        const QRectF borderBox = toRectF(layer.border_box);
        if (borderBox.width() <= 0 || borderBox.height() <= 0) {
            return;
        }
        painter->save();
        applyLayerClip(painter, layer);
        const QPainterPath path = roundedRectPath(borderBox, layer.border_radius);
        if (!path.isEmpty()) {
            painter->fillPath(path, toQColor(color));
        }
        painter->restore();
    }

    void draw_linear_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer& layer,
                              const litehtml::background_layer::linear_gradient& gradient) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter) {
            return;
        }
        const QRectF borderBox = toRectF(layer.border_box);
        if (borderBox.width() <= 0 || borderBox.height() <= 0) {
            return;
        }
        QLinearGradient grad(QPointF(gradient.start.x, gradient.start.y),
                             QPointF(gradient.end.x, gradient.end.y));
        applyColorPoints(grad, gradient.color_points);
        painter->save();
        applyLayerClip(painter, layer);
        const QPainterPath path = roundedRectPath(borderBox, layer.border_radius);
        if (!path.isEmpty()) {
            painter->fillPath(path, QBrush(grad));
        }
        painter->restore();
    }

    void draw_radial_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer& layer,
                              const litehtml::background_layer::radial_gradient& gradient) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter) {
            return;
        }
        const QRectF borderBox = toRectF(layer.border_box);
        if (borderBox.width() <= 0 || borderBox.height() <= 0) {
            return;
        }
        const qreal radius = qMax<qreal>(1.0, qMax(gradient.radius.x, gradient.radius.y));
        QRadialGradient grad(QPointF(gradient.position.x, gradient.position.y), radius);
        applyColorPoints(grad, gradient.color_points);
        painter->save();
        applyLayerClip(painter, layer);
        const QPainterPath path = roundedRectPath(borderBox, layer.border_radius);
        if (!path.isEmpty()) {
            painter->fillPath(path, QBrush(grad));
        }
        painter->restore();
    }

    void draw_conic_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer& layer,
                             const litehtml::background_layer::conic_gradient& gradient) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter) {
            return;
        }
        const QRectF borderBox = toRectF(layer.border_box);
        if (borderBox.width() <= 0 || borderBox.height() <= 0) {
            return;
        }
        // CSS conic 0deg 在正上方顺时针；Qt 角度自 3 点钟方向逆时针。
        QConicalGradient grad(QPointF(gradient.position.x, gradient.position.y), 90.0 - gradient.angle);
        applyColorPoints(grad, gradient.color_points);
        painter->save();
        applyLayerClip(painter, layer);
        const QPainterPath path = roundedRectPath(borderBox, layer.border_radius);
        if (!path.isEmpty()) {
            painter->fillPath(path, QBrush(grad));
        }
        painter->restore();
    }

    void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders& borders,
                      const litehtml::position& drawPos, bool) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter) {
            return;
        }
        const QRectF box = toRectF(drawPos);
        if (box.width() <= 0 || box.height() <= 0) {
            return;
        }
        auto visible = [](const litehtml::border& b) {
            return b.width > 0 && b.style > litehtml::border_style_hidden;
        };
        const bool vl = visible(borders.left);
        const bool vr = visible(borders.right);
        const bool vt = visible(borders.top);
        const bool vb = visible(borders.bottom);
        if (!vl && !vr && !vt && !vb) {
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        auto styleIsLinePattern = [](const litehtml::border& b) {
            return b.style == litehtml::border_style_dashed || b.style == litehtml::border_style_dotted;
        };
        if ((vl && styleIsLinePattern(borders.left)) || (vr && styleIsLinePattern(borders.right))
            || (vt && styleIsLinePattern(borders.top)) || (vb && styleIsLinePattern(borders.bottom))) {
            // 虚线/点线：逐边画线（圆角场景近似处理）。
            auto drawSide = [&](const litehtml::border& b, const QLineF& line) {
                if (!visible(b)) {
                    return;
                }
                const Qt::PenStyle ps = (b.style == litehtml::border_style_dotted)
                    ? Qt::DotLine : Qt::DashLine;
                QPen pen(toQColor(b.color), b.width, ps);
                pen.setCapStyle(Qt::FlatCap);
                painter->setPen(pen);
                painter->drawLine(line);
            };
            drawSide(borders.top, QLineF(box.left() + borders.left.width / 2.0, box.top() + borders.top.width / 2.0,
                                         box.right() - borders.right.width / 2.0, box.top() + borders.top.width / 2.0));
            drawSide(borders.bottom, QLineF(box.left() + borders.left.width / 2.0, box.bottom() - borders.bottom.width / 2.0,
                                            box.right() - borders.right.width / 2.0, box.bottom() - borders.bottom.width / 2.0));
            drawSide(borders.left, QLineF(box.left() + borders.left.width / 2.0, box.top() + borders.top.width / 2.0,
                                          box.left() + borders.left.width / 2.0, box.bottom() - borders.bottom.width / 2.0));
            drawSide(borders.right, QLineF(box.right() - borders.right.width / 2.0, box.top() + borders.top.width / 2.0,
                                           box.right() - borders.right.width / 2.0, box.bottom() - borders.bottom.width / 2.0));
            painter->restore();
            return;
        }

        const qreal lw = vl ? borders.left.width : 0.0;
        const qreal rw = vr ? borders.right.width : 0.0;
        const qreal tw = vt ? borders.top.width : 0.0;
        const qreal bw = vb ? borders.bottom.width : 0.0;
        const QPainterPath outer = roundedRectPath(box, borders.radius);
        const QRectF innerRect(box.left() + lw, box.top() + tw,
                               qMax<qreal>(0.0, box.width() - lw - rw),
                               qMax<qreal>(0.0, box.height() - tw - bw));
        litehtml::border_radiuses innerRadius;
        const qreal maxInset = qMax(qMax(lw, rw), qMax(tw, bw));
        innerRadius.top_left_x = innerRadius.top_left_y = qMax<qreal>(0.0, borders.radius.top_left_x - maxInset);
        innerRadius.top_right_x = innerRadius.top_right_y = qMax<qreal>(0.0, borders.radius.top_right_x - maxInset);
        innerRadius.bottom_right_x = innerRadius.bottom_right_y = qMax<qreal>(0.0, borders.radius.bottom_right_x - maxInset);
        innerRadius.bottom_left_x = innerRadius.bottom_left_y = qMax<qreal>(0.0, borders.radius.bottom_left_x - maxInset);
        const QPainterPath inner = roundedRectPath(innerRect, innerRadius);
        QPainterPath ring = inner.isEmpty() ? outer : outer.subtracted(inner);
        if (ring.isEmpty()) {
            ring = outer;
        }
        if (ring.isEmpty()) {
            painter->restore();
            return;
        }

        QColor commonColor;
        bool sameColor = true;
        bool haveColor = false;
        auto consider = [&](const litehtml::border& b, bool vis) {
            if (!vis) {
                return;
            }
            const QColor c = toQColor(b.color);
            if (!haveColor) {
                commonColor = c;
                haveColor = true;
            } else if (c != commonColor) {
                sameColor = false;
            }
        };
        consider(borders.left, vl);
        consider(borders.right, vr);
        consider(borders.top, vt);
        consider(borders.bottom, vb);

        if (sameColor) {
            painter->fillPath(ring, commonColor);
        } else {
            auto fillSide = [&](const QRectF& clipRect, const litehtml::border& b, bool vis) {
                if (!vis) {
                    return;
                }
                painter->save();
                painter->setClipRect(clipRect, Qt::IntersectClip);
                painter->fillPath(ring, toQColor(b.color));
                painter->restore();
            };
            fillSide(QRectF(box.left(), box.top(), lw, box.height()), borders.left, vl);
            fillSide(QRectF(box.right() - rw, box.top(), rw, box.height()), borders.right, vr);
            fillSide(QRectF(box.left(), box.top(), box.width(), tw), borders.top, vt);
            fillSide(QRectF(box.left(), box.bottom() - bw, box.width(), bw), borders.bottom, vb);
        }
        painter->restore();
    }

    void draw_box_shadow(litehtml::uint_ptr hdc, const litehtml::position& borderBox,
                         const litehtml::border_radiuses& radius,
                         const litehtml::box_shadow& shadow) override
    {
        QPainter* painter = painterFrom(hdc);
        if (!painter || !shadow.valid || shadow.color.alpha == 0) {
            return;
        }
        const QRectF elementBox = toRectF(borderBox);
        if (elementBox.width() <= 0 || elementBox.height() <= 0) {
            return;
        }
        QRectF shadowBox = elementBox.translated(shadow.offset_x, shadow.offset_y);
        shadowBox.adjust(-shadow.spread, -shadow.spread, shadow.spread, shadow.spread);
        if (shadowBox.width() <= 0 || shadowBox.height() <= 0) {
            return;
        }
        const qreal blur = qMax<qreal>(0.0, shadow.blur);
        const int margin = static_cast<int>(std::ceil(blur * 2.0)) + 2;
        const QRectF imageRect = shadowBox.adjusted(-margin, -margin, margin, margin);
        const qreal shadowScale = qBound<qreal>(0.25, options_.scale, 2.0);
        const QSize pixelSize(qMax(1, static_cast<int>(std::ceil(imageRect.width() * shadowScale))),
                              qMax(1, static_cast<int>(std::ceil(imageRect.height() * shadowScale))));
        if (static_cast<qint64>(pixelSize.width()) * pixelSize.height() > 16 * 1024 * 1024) {
            return;
        }
        QImage shadowImage(pixelSize, QImage::Format_ARGB32_Premultiplied);
        if (shadowImage.isNull()) {
            return;
        }
        shadowImage.fill(Qt::transparent);
        QPainter sp(&shadowImage);
        sp.setRenderHint(QPainter::Antialiasing, true);
        sp.scale(shadowScale, shadowScale);
        sp.translate(-imageRect.topLeft());
        litehtml::border_radiuses shadowRadius;
        const qreal spreadAdd = shadow.spread;
        shadowRadius.top_left_x = shadowRadius.top_left_y = qMax<qreal>(0.0, radius.top_left_x + spreadAdd);
        shadowRadius.top_right_x = shadowRadius.top_right_y = qMax<qreal>(0.0, radius.top_right_x + spreadAdd);
        shadowRadius.bottom_right_x = shadowRadius.bottom_right_y = qMax<qreal>(0.0, radius.bottom_right_x + spreadAdd);
        shadowRadius.bottom_left_x = shadowRadius.bottom_left_y = qMax<qreal>(0.0, radius.bottom_left_y + spreadAdd);
        sp.fillPath(roundedRectPath(shadowBox, shadowRadius), toQColor(shadow.color));
        sp.end();
        if (blur > 0) {
            const int blurRadius = qMax(1, static_cast<int>(std::round(blur * shadowScale / 2.0)));
            boxBlurArgb32(shadowImage, blurRadius);
            boxBlurArgb32(shadowImage, blurRadius);
        }

        QPainterPath clipPath;
        clipPath.addRect(imageRect);
        const QPainterPath elementPath = roundedRectPath(elementBox, radius);
        if (!elementPath.isEmpty()) {
            clipPath = clipPath.subtracted(elementPath);
        }
        painter->save();
        painter->setClipPath(clipPath, Qt::IntersectClip);
        painter->drawImage(imageRect, shadowImage);
        painter->restore();
    }

    void set_caption(const char*) override {}
    void set_base_url(const char*) override {}

    void link(const std::shared_ptr<litehtml::document>&, const litehtml::element::ptr&) override
    {
        noteBlocked(blocked_, QStringLiteral("html:link"));
    }

    void on_anchor_click(const char*, const litehtml::element::ptr&) override {}
    void on_mouse_event(const litehtml::element::ptr&, litehtml::mouse_event) override {}
    void set_cursor(const char*) override {}

    void import_css(litehtml::string& text, const litehtml::string& url, litehtml::string& baseurl) override
    {
        text.clear();
        baseurl.clear();
        QString item = QStringLiteral("css:@import");
        if (!url.empty()) {
            item += QLatin1Char(' ') + QString::fromUtf8(url.c_str()).left(80);
        }
        noteBlocked(blocked_, item);
        noteBlocked(blocked_, QStringLiteral("css:@import"));
    }

    void set_clip(const litehtml::position& pos, const litehtml::border_radiuses& bdrRadius) override
    {
        if (!activePainter_) {
            return;
        }
        activePainter_->save();
        const QRectF rect = toRectF(pos);
        activePainter_->setClipRect(rect, Qt::IntersectClip);
        if (hasAnyRadius(bdrRadius)) {
            const QPainterPath path = roundedRectPath(rect, bdrRadius);
            if (!path.isEmpty()) {
                activePainter_->setClipPath(path, Qt::IntersectClip);
            }
        }
        ++clipDepth_;
    }

    void del_clip() override
    {
        if (activePainter_ && clipDepth_ > 0) {
            activePainter_->restore();
            --clipDepth_;
        }
    }

    void get_viewport(litehtml::position& viewport) const override
    {
        viewport.x = 0;
        viewport.y = 0;
        viewport.width = static_cast<litehtml::pixel_t>(options_.width);
        viewport.height = static_cast<litehtml::pixel_t>(qMax(1, options_.viewportHeight));
    }

    litehtml::element::ptr create_element(const char*, const litehtml::string_map&,
                                          const std::shared_ptr<litehtml::document>&) override
    {
        return nullptr;
    }

    void get_media_features(litehtml::media_features& media) const override
    {
        media.type = litehtml::media_type_screen;
        media.width = static_cast<litehtml::pixel_t>(options_.width);
        media.height = static_cast<litehtml::pixel_t>(qMax(1, options_.viewportHeight));
        media.device_width = media.width;
        media.device_height = media.height;
        media.color = 8;
        media.color_index = 0;
        media.monochrome = 0;
        media.resolution = 96;
    }

    void get_language(litehtml::string& language, litehtml::string& culture) const override
    {
        language = "zh";
        culture = "CN";
    }

    litehtml::string resolve_color(const litehtml::string&) const override { return litehtml::string(); }

private:
    QPainter* painterFrom(litehtml::uint_ptr hdc) const
    {
        if (!hdc) {
            return nullptr;
        }
        return reinterpret_cast<QPainter*>(hdc);
    }

    static void applyColorPoints(QGradient& gradient,
                                 const std::vector<litehtml::background_layer::color_point>& points)
    {
        if (points.empty()) {
            return;
        }
        for (const auto& pt : points) {
            const qreal offset = qBound<qreal>(0.0, pt.offset, 1.0);
            gradient.setColorAt(offset, toQColor(pt.color));
        }
    }

    QString resolveSafeImagePath(const QString& src, const QString& baseUrl, QString* reason) const
    {
        if (baseCanonical_.isEmpty()) {
            if (reason) *reason = QStringLiteral("baseDir 为空");
            return QString();
        }
        if (src.isEmpty() || src.contains(QChar::Null)) {
            if (reason) *reason = QStringLiteral("空路径");
            return QString();
        }
        QString raw = src.trimmed();
        if (!baseUrl.isEmpty() && isSafeRelativeResourcePath(baseUrl)) {
            // CSS 相对 baseUrl 资源：若 baseurl 为目录前缀则拼接；否则直接使用 src。
            const QFileInfo baseInfo(baseUrl);
            if (baseInfo.suffix().isEmpty()) {
                raw = baseUrl.trimmed() + QLatin1Char('/') + raw;
            }
        }
        if (!isSafeRelativeResourcePath(raw)) {
            if (reason) *reason = QStringLiteral("远程/协议/绝对路径");
            return QString();
        }
        const QString decoded = QUrl::fromPercentEncoding(raw.toUtf8());
        if (decoded.isEmpty() || decoded.contains(QChar::Null)) {
            if (reason) *reason = QStringLiteral("解码失败");
            return QString();
        }
        if (!isSafeRelativeResourcePath(decoded)) {
            if (reason) *reason = QStringLiteral("解码后路径不安全");
            return QString();
        }
        if (decoded.contains(QLatin1String(".svg"), Qt::CaseInsensitive)) {
            if (reason) *reason = QStringLiteral("禁止 SVG");
            return QString();
        }
        const QString candidate = QDir(baseCanonical_).absoluteFilePath(decoded);
        const QFileInfo info(candidate);
        if (!info.exists() || !info.isFile()) {
            if (reason) *reason = QStringLiteral("文件不存在");
            return QString();
        }
        const QString canonical = info.canonicalFilePath();
        if (canonical.isEmpty() || !isPathInsideDirectory(baseCanonical_, canonical)) {
            if (reason) *reason = QStringLiteral("越界路径");
            return QString();
        }
        if (!isAllowedRasterSuffix(canonical)) {
            if (reason) *reason = QStringLiteral("非栅格图片扩展名");
            return QString();
        }
        return canonical;
    }

    QImage loadImage(const QString& src, const QString& baseUrl)
    {
        const QString embeddedSrc = src.trimmed();
        if (isSafeEmbeddedResourceUrl(embeddedSrc)) {
            const QString key = QStringLiteral("embedded:") + embeddedSrc;
            if (images_.contains(key)) {
                return images_.value(key);
            }
            if (rejectedKeys_.contains(key)) {
                return QImage();
            }
            if (images_.size() >= options_.maxImages) {
                rejectedKeys_.insert(key);
                noteBlocked(blocked_, QStringLiteral("image:图片数量超限"));
                return QImage();
            }
            const QImage image = options_.embeddedImages.value(embeddedSrc);
            if (image.isNull() || !isWithinImageLimits(image.size(), options_)) {
                rejectedKeys_.insert(key);
                noteBlocked(blocked_, QStringLiteral("image:内部资源缺失或超限"));
                return QImage();
            }
            images_.insert(key, image);
            const qint64 imageBytes = static_cast<qint64>(image.width()) * image.height() * 4;
            if (cacheBytes_ + imageBytes <= options_.maxImageCacheBytes) {
                cacheBytes_ += imageBytes;
            }
            return image;
        }
        QString reason;
        const QString canonical = resolveSafeImagePath(src, baseUrl, &reason);
        const QString cacheKey = canonical.isEmpty() ? QStringLiteral("reject:") + src : canonical;
        if (images_.contains(cacheKey)) {
            return images_.value(cacheKey);
        }
        if (rejectedKeys_.contains(cacheKey)) {
            return QImage();
        }
        if (canonical.isEmpty()) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:") + reason);
            return QImage();
        }
        if (images_.size() >= options_.maxImages) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:图片数量超限"));
            return QImage();
        }
        const QFileInfo info(canonical);
        if (info.size() <= 0 || info.size() > options_.maxImageBytes) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:文件大小超限"));
            return QImage();
        }
        QImageReader reader(canonical);
        reader.setAutoTransform(true);
        const QString format = reader.format().toLower();
        if (!format.isEmpty() && !isAllowedRasterFormat(format)) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:格式不允许"));
            return QImage();
        }
        const QSize headerSize = reader.size();
        if (headerSize.isValid() && !isWithinImageLimits(headerSize, options_)) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:尺寸/像素超限"));
            return QImage();
        }
        QImage image = reader.read();
        if (image.isNull()) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:解码失败"));
            return QImage();
        }
        if (!isWithinImageLimits(image.size(), options_)) {
            rejectedKeys_.insert(cacheKey);
            noteBlocked(blocked_, QStringLiteral("image:尺寸/像素超限"));
            return QImage();
        }
        const qint64 imageBytes = static_cast<qint64>(image.width()) * image.height() * 4;
        if (cacheBytes_ + imageBytes <= options_.maxImageCacheBytes) {
            images_.insert(cacheKey, image);
            cacheBytes_ += imageBytes;
        } else {
            // 超出缓存预算：仍返回本次解码结果但不驻留缓存。
            images_.insert(cacheKey, image);
            images_.remove(cacheKey);
        }
        return image;
    }

    HighFidelityRenderOptions options_;
    QStringList* blocked_ = nullptr;
    std::string defaultFontName_;
    QString baseCanonical_;
    QHash<litehtml::uint_ptr, FontEntry*> fonts_;
    QHash<QString, QImage> images_;
    QSet<QString> rejectedKeys_;
    qint64 cacheBytes_ = 0;
    QPainter* activePainter_ = nullptr;
    int clipDepth_ = 0;
};

// ---- 链接/锚点/图片信息提取 ----

void collectTreeInfo(const litehtml::element::ptr& el,
                     const HtmlContainer& container,
                     QVector<HighFidelityLink>& links,
                     QVector<HighFidelityAnchor>& anchors,
                     QVector<HighFidelityImageInfo>& images,
                     const QRectF& nearestBlockRect = QRectF())
{
    if (!el) {
        return;
    }
    const char* rawTag = el->get_tagName();
    const QString tag = rawTag ? QString::fromLatin1(rawTag).toLower() : QString();
    litehtml::position pos = el->get_placement();
    if ((pos.width <= 0 || pos.height <= 0) && tag != QLatin1String("body") && tag != QLatin1String("html")) {
        if (auto ri = el->get_render_item()) {
            litehtml::position::vector boxes;
            ri->get_inline_boxes(boxes);
            if (!boxes.empty()) {
                litehtml::position unionPos = boxes.front();
                for (const auto& b : boxes) {
                    const qreal left = qMin(unionPos.left(), b.left());
                    const qreal top = qMin(unionPos.top(), b.top());
                    const qreal right = qMax(unionPos.right(), b.right());
                    const qreal bottom = qMax(unionPos.bottom(), b.bottom());
                    unionPos.x = left;
                    unionPos.y = top;
                    unionPos.width = right - left;
                    unionPos.height = bottom - top;
                }
                pos = unionPos;
            }
        }
    }
    const QRectF rect(pos.x, pos.y, pos.width, pos.height);
    static const QSet<QString> kBlockAnchorTags = {
        QStringLiteral("h1"), QStringLiteral("h2"), QStringLiteral("h3"), QStringLiteral("h4"),
        QStringLiteral("h5"), QStringLiteral("h6"), QStringLiteral("p"), QStringLiteral("li"),
        QStringLiteral("div"), QStringLiteral("section"), QStringLiteral("details"),
        QStringLiteral("summary"), QStringLiteral("figure"), QStringLiteral("blockquote"),
        QStringLiteral("td"), QStringLiteral("th"), QStringLiteral("dt"), QStringLiteral("dd")
    };
    const QRectF blockRect = (kBlockAnchorTags.contains(tag) && rect.width() > 0.0 && rect.height() > 0.0)
        ? rect
        : nearestBlockRect;
    if (tag == QLatin1String("a")) {
        const char* href = el->get_attr("href");
        if (href && *href) {
            HighFidelityLink link;
            link.rect = rect;
            link.href = QString::fromUtf8(href);
            const char* title = el->get_attr("title");
            if (title) {
                link.title = QString::fromUtf8(title);
            }
            links.append(link);
        }
    } else if (tag == QLatin1String("img")) {
        const char* src = el->get_attr("src");
        HighFidelityImageInfo info;
        info.rect = rect;
        info.src = src ? QString::fromUtf8(src) : QString();
        info.loaded = !info.src.isEmpty() && container.isImageAvailable(info.src);
        info.blocked = !info.src.isEmpty() && !info.loaded;
        images.append(info);
    }
    const char* idAttr = el->get_attr("id");
    if (idAttr && *idAttr) {
        HighFidelityAnchor anchor;
        anchor.rect = rect;
        anchor.id = QString::fromUtf8(idAttr);
        anchors.append(anchor);
    } else if (tag == QLatin1String("a")) {
        // Markdown 标题锚点使用 <a name="slug">（与 TOC 的 href="#slug" 对应）。
        const char* nameAttr = el->get_attr("name");
        if (nameAttr && *nameAttr) {
            HighFidelityAnchor anchor;
            anchor.rect = rect;
            const bool emptyRect = rect.width() <= 0.0 || rect.height() <= 0.0
                || (qFuzzyIsNull(rect.top()) && blockRect.top() > 0.0);
            if (emptyRect && blockRect.isValid() && !blockRect.isEmpty()) {
                anchor.rect = blockRect;
            }
            anchor.id = QString::fromUtf8(nameAttr);
            anchors.append(anchor);
        }
    }
    for (const auto& child : el->children()) {
        collectTreeInfo(child, container, links, anchors, images, blockRect);
    }
}

} // namespace

QString HighFidelityHtmlRenderer::defaultCss(const HighFidelityRenderOptions& rawOptions)
{
    HighFidelityRenderOptions o = rawOptions;
    const QString bg = hexColor(o.background.isValid() ? o.background : QColor(o.dark ? QStringLiteral("#0E1014") : QStringLiteral("#FFFFFF")));
    const QString fg = hexColor(o.foreground.isValid() ? o.foreground : QColor(o.dark ? QStringLiteral("#DDE2E8") : QStringLiteral("#1F2328")));
    const QString heading = hexColor(o.headingColor.isValid() ? o.headingColor : QColor(o.dark ? QStringLiteral("#F1F5F9") : QStringLiteral("#111827")));
    const QString muted = hexColor(o.mutedColor.isValid() ? o.mutedColor : QColor(o.dark ? QStringLiteral("#8B93A1") : QStringLiteral("#676F79")));
    const QString link = hexColor(o.linkColor.isValid() ? o.linkColor : QColor(o.dark ? QStringLiteral("#5BC0DA") : QStringLiteral("#085DC2")));
    const QString codeBg = hexColor(o.codeBackground.isValid() ? o.codeBackground : QColor(o.dark ? QStringLiteral("#171A20") : QStringLiteral("#F6F8FA")));
    const QString codeFg = hexColor(o.codeForeground.isValid() ? o.codeForeground : QColor(o.dark ? QStringLiteral("#DDE2E8") : QStringLiteral("#1F2328")));
    const QString border = hexColor(o.borderColor.isValid() ? o.borderColor : QColor(o.dark ? QStringLiteral("#282D36") : QStringLiteral("#D0D7DE")));
    const QString accent = hexColor(o.accentColor.isValid() ? o.accentColor : QColor(o.dark ? QStringLiteral("#5BC0DA") : QStringLiteral("#085DC2")));
    const QString family = o.fontFamily.trimmed().isEmpty()
        ? QStringLiteral("\"Noto Sans CJK SC\", \"Noto Sans SC\", \"Source Han Sans SC\", \"Microsoft YaHei\", \"PingFang SC\", \"WenQuanYi Micro Hei\", \"DejaVu Sans\", sans-serif")
        : o.fontFamily;
    const QString markBg = o.dark ? QStringLiteral("#5A4A12") : QStringLiteral("#FFF3A3");
    const QString markFg = o.dark ? QStringLiteral("#F5E6A8") : QStringLiteral("#1F2328");
    const QString surface = o.dark ? QStringLiteral("#151920") : QStringLiteral("#FFFFFF");
    const int base = qMax(8, o.fontSizePx);
    const qreal lineHeight = o.lineHeight > 0.5 ? o.lineHeight : 1.6;

    QString css = QStringLiteral(R"CSS(
:root {
  --qingmo-bg: %bg%; --qingmo-fg: %fg%; --qingmo-heading: %heading%;
  --qingmo-muted: %muted%; --qingmo-link: %link%; --qingmo-accent: %accent%;
  --qingmo-border: %border%; --qingmo-code-bg: %codeBg%; --qingmo-code-fg: %codeFg%;
  --qingmo-surface: %surface%;
}
html { display: block; background-color: transparent; }
body {
  margin: 0; padding: 0; background-color: transparent; color: %fg%;
  font-family: %family%; font-size: %base%px; line-height: %lh%;
  word-wrap: break-word;
}
h1, h2, h3, h4, h5, h6 { color: %heading%; font-weight: 600; margin: 1.1em 0 0.55em 0; line-height: 1.3; }
h1 { font-size: %h1%px; margin-top: 0.9em; }
h2 { font-size: %h2%px; }
h3 { font-size: %h3%px; }
h4 { font-size: %h4%px; }
h5 { font-size: %h5%px; }
h6 { font-size: %h6%px; color: %muted%; }
p { margin: 0.7em 0; }
a { color: %link%; text-decoration: underline; }
a:visited { color: %link%; }
code { font-family: "JetBrains Mono", "DejaVu Sans Mono", "Liberation Mono", Consolas, monospace; font-size: 0.92em; color: %codeFg%; background-color: %codeBg%; padding: 1px 4px; border-radius: 4px; }
pre { font-family: "JetBrains Mono", "DejaVu Sans Mono", "Liberation Mono", Consolas, monospace; font-size: 0.92em; color: %codeFg%; background-color: %codeBg%; margin: 0.8em 0; padding: 12px; border-radius: 8px; border: 1px solid %border%; white-space: pre-wrap; }
pre code { background-color: transparent; color: %codeFg%; padding: 0; border-radius: 0; font-size: 1em; }
blockquote { margin: 0.8em 0; padding: 0.4em 0 0.4em 14px; border-left: 3px solid %accent%; color: %muted%; }
ul, ol { margin: 0.6em 0; padding-left: 28px; }
li { margin: 0.2em 0; }
table { border-collapse: collapse; margin: 0.8em 0; }
th, td { border: 1px solid %border%; padding: 6px 10px; vertical-align: top; }
th { background-color: %codeBg%; color: %heading%; font-weight: 600; text-align: left; }
hr { border: none; border-top: 1px solid %border%; margin: 1.1em 0; height: 0; }
img { max-width: 100%; }
mark { background-color: %markBg%; color: %markFg%; padding: 0 2px; border-radius: 2px; }
kbd { font-family: "JetBrains Mono", "DejaVu Sans Mono", Consolas, monospace; font-size: 0.88em; background-color: %codeBg%; color: %codeFg%; border: 1px solid %border%; border-radius: 4px; padding: 1px 5px; }
sub, sup { font-size: 0.75em; }
del, s { text-decoration: line-through; }
details { display: block; border: 1px solid %border%; border-radius: 6px; margin: 0.7em 0; padding: 6px 10px; }
summary { font-weight: 600; }
figure { margin: 0.8em 0; }
figcaption { color: %muted%; font-size: 0.9em; }
)CSS");
    css.replace(QStringLiteral("%fg%"), fg);
    css.replace(QStringLiteral("%heading%"), heading);
    css.replace(QStringLiteral("%muted%"), muted);
    css.replace(QStringLiteral("%link%"), link);
    css.replace(QStringLiteral("%codeBg%"), codeBg);
    css.replace(QStringLiteral("%codeFg%"), codeFg);
    css.replace(QStringLiteral("%border%"), border);
    css.replace(QStringLiteral("%accent%"), accent);
    css.replace(QStringLiteral("%family%"), family);
    css.replace(QStringLiteral("%markBg%"), markBg);
    css.replace(QStringLiteral("%markFg%"), markFg);
    css.replace(QStringLiteral("%bg%"), bg);
    css.replace(QStringLiteral("%surface%"), surface);
    css.replace(QStringLiteral("%base%"), QString::number(base));
    css.replace(QStringLiteral("%lh%"), QString::number(lineHeight, 'f', 2));
    css.replace(QStringLiteral("%h1%"), QString::number(qRound(base * 1.9)));
    css.replace(QStringLiteral("%h2%"), QString::number(qRound(base * 1.58)));
    css.replace(QStringLiteral("%h3%"), QString::number(qRound(base * 1.32)));
    css.replace(QStringLiteral("%h4%"), QString::number(qRound(base * 1.15)));
    css.replace(QStringLiteral("%h5%"), QString::number(qRound(base * 1.03)));
    css.replace(QStringLiteral("%h6%"), QString::number(qRound(base * 0.95)));
    return css;
}

HighFidelityRenderResult HighFidelityHtmlRenderer::renderHtml(const QString& html,
                                                              const HighFidelityRenderOptions& rawOptions)
{
    HighFidelityRenderResult result;
    HighFidelityRenderOptions options = rawOptions;
    if (!options.background.isValid()) {
        options.background = QColor(options.dark ? QStringLiteral("#0E1014") : QStringLiteral("#FFFFFF"));
    }
    if (!options.foreground.isValid()) {
        options.foreground = QColor(options.dark ? QStringLiteral("#DDE2E8") : QStringLiteral("#1F2328"));
    }
    if (!options.scale || options.scale <= 0.0 || options.scale > 4.0) {
        result.error = QStringLiteral("scale 必须位于 (0, 4] 区间");
        return result;
    }
    if (options.width < 32 || options.width > 20000) {
        result.error = QStringLiteral("布局宽度无效（允许 32~20000 px）");
        return result;
    }
    if (options.fontSizePx < 6 || options.fontSizePx > 200) {
        options.fontSizePx = 16;
    }
    if (html.trimmed().isEmpty()) {
        result.error = QStringLiteral("HTML 内容为空");
        return result;
    }
    if (html.size() > options.maxHtmlChars) {
        result.error = QStringLiteral("HTML 超过大小上限（%1 字符）").arg(options.maxHtmlChars);
        return result;
    }

    QStringList blocked;
    const QString safeHtml = sanitizeHtml(html, &blocked);
    QString appCss = defaultCss(options);
    if (!options.extraCss.trimmed().isEmpty()) {
        appCss += QLatin1Char('\n') + sanitizeCss(options.extraCss, &blocked) + QLatin1Char('\n');
    }
    // 默认/主题/自定义 CSS 作为作者样式表注入到文档原有 <style> 之前：
    // litehtml 的 user_styles 会无条件覆盖文档作者样式（无视优先级），导致 .hero h1 等选择器失效；
    // 注入为作者样式后与文档 <style> 一起按 CSS 优先级与源码顺序层叠。
    QString styledHtml = safeHtml;
    if (!appCss.trimmed().isEmpty()) {
        QString escapedCss = appCss;
        escapedCss.replace(QStringLiteral("</style"), QStringLiteral("<\\/style"), Qt::CaseInsensitive);
        const QString styleBlock = QStringLiteral("<style>") + escapedCss + QStringLiteral("</style>");
        static const QRegularExpression headOpenRe(
            QStringLiteral("<head\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch headMatch = headOpenRe.match(styledHtml);
        if (headMatch.hasMatch()) {
            styledHtml.insert(headMatch.capturedEnd(), styleBlock);
        } else {
            static const QRegularExpression htmlOpenRe(
                QStringLiteral("<html\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
            const QRegularExpressionMatch htmlMatch = htmlOpenRe.match(styledHtml);
            if (htmlMatch.hasMatch()) {
                styledHtml.insert(htmlMatch.capturedEnd(),
                                  QStringLiteral("<head>") + styleBlock + QStringLiteral("</head>"));
            } else {
                styledHtml.prepend(styleBlock + QLatin1Char('\n'));
            }
        }
    }

    HtmlContainer container(options, &blocked);
    litehtml::document::ptr doc;
    try {
        const std::string htmlUtf8 = styledHtml.toUtf8().toStdString();
        const litehtml::estring htmlString(htmlUtf8, litehtml::encoding::utf_8, litehtml::confidence::certain);
        doc = litehtml::document::createFromString(htmlString, &container, litehtml::master_css);
    } catch (const std::exception& ex) {
        result.error = QStringLiteral("HTML 解析失败：%1").arg(QString::fromUtf8(ex.what()));
        result.blockedResources = blocked;
        return result;
    } catch (...) {
        result.error = QStringLiteral("HTML 解析失败（未知异常）");
        result.blockedResources = blocked;
        return result;
    }
    if (!doc || !doc->root()) {
        result.error = QStringLiteral("HTML 解析失败：文档根为空");
        result.blockedResources = blocked;
        return result;
    }

    doc->render(static_cast<litehtml::pixel_t>(options.width));
    const qreal rawHeight = doc->height();
    if (rawHeight > static_cast<qreal>(options.maxHeight)) {
        result.error = QStringLiteral("渲染高度超过上限（%1 px > %2 px）")
                           .arg(qRound(rawHeight)).arg(options.maxHeight);
        result.blockedResources = blocked;
        result.contentWidth = options.width;
        result.contentHeight = qRound(rawHeight);
        return result;
    }
    const int contentHeight = qMax(1, qRound(rawHeight));
    const int pixelWidth = qMax(1, qRound(options.width * options.scale));
    const int pixelHeight = qMax(1, qRound(contentHeight * options.scale));
    if (static_cast<qint64>(pixelWidth) * pixelHeight > 100000000LL) {
        result.error = QStringLiteral("输出像素尺寸过大");
        result.blockedResources = blocked;
        return result;
    }

    QImage image(pixelWidth, pixelHeight, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        result.error = QStringLiteral("无法分配输出图片");
        result.blockedResources = blocked;
        return result;
    }
    image.fill(options.background);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.scale(options.scale, options.scale);
        litehtml::position clip(0, 0, static_cast<litehtml::pixel_t>(options.width),
                                static_cast<litehtml::pixel_t>(contentHeight));
        container.setActivePainter(&painter);
        doc->draw(reinterpret_cast<litehtml::uint_ptr>(&painter), 0, 0, &clip);
        container.setActivePainter(nullptr);
        painter.end();
    }
    image.setDevicePixelRatio(options.scale);

    collectTreeInfo(doc->root(), container, result.links, result.anchors, result.images);
    std::stable_sort(result.links.begin(), result.links.end(),
                     [](const HighFidelityLink& a, const HighFidelityLink& b) {
                         if (!qFuzzyCompare(a.rect.top() + 1.0, b.rect.top() + 1.0)) {
                             return a.rect.top() < b.rect.top();
                         }
                         return a.rect.left() < b.rect.left();
                     });
    std::stable_sort(result.anchors.begin(), result.anchors.end(),
                     [](const HighFidelityAnchor& a, const HighFidelityAnchor& b) {
                         return a.id < b.id;
                     });

    doc.reset();
    container.setActivePainter(nullptr);

    result.ok = true;
    result.image = image;
    result.contentWidth = options.width;
    result.contentHeight = contentHeight;
    result.documentSize = QSizeF(options.width, contentHeight);
    result.blockedResources = blocked;
    result.loadedImageCount = container.loadedImageCount();
    return result;
}

} // namespace qingmo
