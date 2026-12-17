// QingMo - 富文本 HTML（Word / Excel / 网页剪贴板）转 Markdown
#include "core/htmltomarkdown.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <utility>
#include <vector>

namespace qingmo {

namespace {

// ---------------------------------------------------------------------------
// 文本与实体处理
// ---------------------------------------------------------------------------

const QHash<QString, QString>& namedEntities()
{
    static const QHash<QString, QString> table = {
        {QStringLiteral("amp"), QStringLiteral("&")},
        {QStringLiteral("lt"), QStringLiteral("<")},
        {QStringLiteral("gt"), QStringLiteral(">")},
        {QStringLiteral("quot"), QStringLiteral("\"")},
        {QStringLiteral("apos"), QStringLiteral("'")},
        {QStringLiteral("nbsp"), QString(QChar(0x00A0))},
        {QStringLiteral("ensp"), QString(QChar(0x2002))},
        {QStringLiteral("emsp"), QString(QChar(0x2003))},
        {QStringLiteral("thinsp"), QString(QChar(0x2009))},
        {QStringLiteral("zwnj"), QString(QChar(0x200C))},
        {QStringLiteral("zwj"), QString(QChar(0x200D))},
        {QStringLiteral("shy"), QString(QChar(0x00AD))},
        {QStringLiteral("ndash"), QStringLiteral("–")},
        {QStringLiteral("mdash"), QStringLiteral("—")},
        {QStringLiteral("hellip"), QStringLiteral("…")},
        {QStringLiteral("lsquo"), QStringLiteral("‘")},
        {QStringLiteral("rsquo"), QStringLiteral("’")},
        {QStringLiteral("ldquo"), QStringLiteral("“")},
        {QStringLiteral("rdquo"), QStringLiteral("”")},
        {QStringLiteral("sbquo"), QStringLiteral("‚")},
        {QStringLiteral("bdquo"), QStringLiteral("„")},
        {QStringLiteral("laquo"), QStringLiteral("«")},
        {QStringLiteral("raquo"), QStringLiteral("»")},
        {QStringLiteral("lsaquo"), QStringLiteral("‹")},
        {QStringLiteral("rsaquo"), QStringLiteral("›")},
        {QStringLiteral("copy"), QStringLiteral("©")},
        {QStringLiteral("reg"), QStringLiteral("®")},
        {QStringLiteral("trade"), QStringLiteral("™")},
        {QStringLiteral("times"), QStringLiteral("×")},
        {QStringLiteral("divide"), QStringLiteral("÷")},
        {QStringLiteral("middot"), QStringLiteral("·")},
        {QStringLiteral("bull"), QStringLiteral("•")},
        {QStringLiteral("deg"), QStringLiteral("°")},
        {QStringLiteral("plusmn"), QStringLiteral("±")},
        {QStringLiteral("sup1"), QStringLiteral("¹")},
        {QStringLiteral("sup2"), QStringLiteral("²")},
        {QStringLiteral("sup3"), QStringLiteral("³")},
        {QStringLiteral("frac12"), QStringLiteral("½")},
        {QStringLiteral("frac14"), QStringLiteral("¼")},
        {QStringLiteral("frac34"), QStringLiteral("¾")},
        {QStringLiteral("cent"), QStringLiteral("¢")},
        {QStringLiteral("pound"), QStringLiteral("£")},
        {QStringLiteral("yen"), QStringLiteral("¥")},
        {QStringLiteral("euro"), QStringLiteral("€")},
        {QStringLiteral("sect"), QStringLiteral("§")},
        {QStringLiteral("para"), QStringLiteral("¶")},
        {QStringLiteral("micro"), QStringLiteral("µ")},
        {QStringLiteral("larr"), QStringLiteral("←")},
        {QStringLiteral("uarr"), QStringLiteral("↑")},
        {QStringLiteral("rarr"), QStringLiteral("→")},
        {QStringLiteral("darr"), QStringLiteral("↓")},
        {QStringLiteral("harr"), QStringLiteral("↔")},
        {QStringLiteral("ne"), QStringLiteral("≠")},
        {QStringLiteral("le"), QStringLiteral("≤")},
        {QStringLiteral("ge"), QStringLiteral("≥")},
        {QStringLiteral("asymp"), QStringLiteral("≈")},
        {QStringLiteral("equiv"), QStringLiteral("≡")},
        {QStringLiteral("infin"), QStringLiteral("∞")},
        {QStringLiteral("radic"), QStringLiteral("√")},
        {QStringLiteral("sum"), QStringLiteral("∑")},
        {QStringLiteral("prod"), QStringLiteral("∏")},
        {QStringLiteral("int"), QStringLiteral("∫")},
        {QStringLiteral("alpha"), QStringLiteral("α")},
        {QStringLiteral("beta"), QStringLiteral("β")},
        {QStringLiteral("gamma"), QStringLiteral("γ")},
        {QStringLiteral("delta"), QStringLiteral("δ")},
        {QStringLiteral("pi"), QStringLiteral("π")},
        {QStringLiteral("sigma"), QStringLiteral("σ")},
        {QStringLiteral("omega"), QStringLiteral("ω")},
    };
    return table;
}

/**
 * 解码 HTML 字符实体（命名实体、十进制与十六进制数字实体）。
 * 未知或格式错误的实体保持原样，避免破坏正文。
 */
QString decodeHtmlEntities(const QString& input)
{
    if (!input.contains(QLatin1Char('&'))) {
        return input;
    }
    QString out;
    out.reserve(input.size());
    const int n = input.size();
    int i = 0;
    while (i < n) {
        const QChar c = input.at(i);
        if (c != QLatin1Char('&')) {
            out += c;
            ++i;
            continue;
        }
        int semi = -1;
        const int limit = qMin(n, i + 48);
        for (int j = i + 1; j < limit; ++j) {
            const QChar ch = input.at(j);
            if (ch == QLatin1Char(';')) {
                semi = j;
                break;
            }
            if (ch.isSpace() || ch == QLatin1Char('<') || ch == QLatin1Char('&')) {
                break;
            }
        }
        if (semi < 0) {
            out += c;
            ++i;
            continue;
        }
        const QString body = input.mid(i + 1, semi - i - 1);
        if (body.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            uint codePoint = 0;
            bool hasDigits = false;
            if (body.size() >= 2
                && (body.at(1) == QLatin1Char('x') || body.at(1) == QLatin1Char('X'))) {
                const QString digits = body.mid(2);
                if (!digits.isEmpty() && digits.size() <= 8) {
                    codePoint = digits.toUInt(&ok, 16);
                    hasDigits = ok;
                }
            } else if (body.size() >= 2) {
                const QString digits = body.mid(1);
                if (digits.size() <= 10) {
                    codePoint = digits.toUInt(&ok, 10);
                    hasDigits = ok;
                }
            }
            if (!hasDigits) {
                out += input.mid(i, semi - i + 1);
                i = semi + 1;
                continue;
            }
            if (codePoint == 0 || codePoint > 0x10FFFFu
                || (codePoint >= 0xD800u && codePoint <= 0xDFFFu)) {
                out += QChar(0xFFFD);
            } else if (codePoint <= 0xFFFFu) {
                out += QChar(static_cast<ushort>(codePoint));
            } else {
                const uint cp = codePoint;
                out += QString::fromUcs4(&cp, 1);
            }
            i = semi + 1;
            continue;
        }
        const auto it = namedEntities().constFind(body);
        if (it != namedEntities().constEnd()) {
            out += it.value();
            i = semi + 1;
        } else {
            out += input.mid(i, semi - i + 1);
            i = semi + 1;
        }
    }
    return out;
}

QString normalizeNewlines(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text;
}

bool isBlankText(const QString& text)
{
    for (const QChar c : text) {
        const ushort u = c.unicode();
        if (c.isSpace()) {
            continue;
        }
        if (u == 0x200B || u == 0x200C || u == 0x200D || u == 0xFEFF) {
            continue;
        }
        return false;
    }
    return true;
}

QString escapeMarkdownText(const QString& text)
{
    QString out;
    out.reserve(text.size() + 16);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '\\': out += QStringLiteral("\\\\"); break;
        case '`': out += QStringLiteral("\\`"); break;
        case '*': out += QStringLiteral("\\*"); break;
        case '_': out += QStringLiteral("\\_"); break;
        case '[': out += QStringLiteral("\\["); break;
        case ']': out += QStringLiteral("\\]"); break;
        case '~': out += QStringLiteral("\\~"); break;
        case '<': out += QStringLiteral("\\<"); break;
        default: out += c; break;
        }
    }
    return out;
}

/** HTML 默认空白折叠：普通流内连续空白与 &nbsp; 合并为单个空格，保留与相邻行内元素的分隔空格。 */
QString normalizeInlineText(const QString& raw)
{
    QString out;
    out.reserve(raw.size() + 1);
    bool pendingSpace = false;
    bool sawContent = false;
    for (const QChar c : raw) {
        const ushort u = c.unicode();
        if (u == 0xFEFF || u == 0x200B) {
            continue;
        }
        if (u == 0x00A0 || c.isSpace()) {
            pendingSpace = true;
            continue;
        }
        if (pendingSpace) {
            out += QLatin1Char(' ');
            pendingSpace = false;
        }
        out += c;
        sawContent = true;
    }
    if (pendingSpace) {
        out += QLatin1Char(' ');
    }
    if (!sawContent) {
        return out.isEmpty() ? QString() : QStringLiteral(" ");
    }
    return out;
}

/** 用于行内代码等需要折叠空白并去掉首尾空格的场景。 */
QString collapseHtmlWhitespace(const QString& raw)
{
    QString out;
    out.reserve(raw.size());
    bool pendingSpace = false;
    for (const QChar c : raw) {
        const ushort u = c.unicode();
        if (u == 0xFEFF || u == 0x200B) {
            continue;
        }
        if (u == 0x00A0 || c.isSpace()) {
            pendingSpace = !out.isEmpty();
            continue;
        }
        if (pendingSpace && !out.isEmpty()) {
            out += QLatin1Char(' ');
        }
        pendingSpace = false;
        out += c;
    }
    return out;
}

// ---------------------------------------------------------------------------
// 容错 HTML 解析（构建轻量 DOM）
// ---------------------------------------------------------------------------

enum class NodeType { Element, Text };

struct Node {
    NodeType type = NodeType::Element;
    QString tag;
    QString text;
    QHash<QString, QString> attrs;
    std::vector<int> children;
};

struct HtmlDocument {
    std::vector<Node> nodes;
    int root = 0;
};

constexpr int kMaxHtmlDepth = 256;

bool isHtmlSpace(QChar c)
{
    return c.isSpace();
}

bool isTagNameStart(QChar c)
{
    return c.isLetter();
}

bool isTagNameChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')
           || c == QLatin1Char(':') || c == QLatin1Char('.');
}

const QSet<QString>& voidTags()
{
    static const QSet<QString> tags = {
        QStringLiteral("area"), QStringLiteral("base"), QStringLiteral("br"),
        QStringLiteral("col"), QStringLiteral("command"), QStringLiteral("embed"),
        QStringLiteral("hr"), QStringLiteral("img"), QStringLiteral("input"),
        QStringLiteral("keygen"), QStringLiteral("link"), QStringLiteral("meta"),
        QStringLiteral("param"), QStringLiteral("source"), QStringLiteral("track"),
        QStringLiteral("wbr"),
    };
    return tags;
}

const QSet<QString>& rawSkipTags()
{
    static const QSet<QString> tags = {
        QStringLiteral("script"), QStringLiteral("style"), QStringLiteral("xml"),
        QStringLiteral("title"), QStringLiteral("noscript"), QStringLiteral("template"),
    };
    return tags;
}

bool isVoidTag(const QString& tag)
{
    return voidTags().contains(tag);
}

bool isRawSkipTag(const QString& tag)
{
    return rawSkipTags().contains(tag);
}

const QSet<QString>& blockTags()
{
    static const QSet<QString> tags = {
        QStringLiteral("address"), QStringLiteral("article"), QStringLiteral("aside"),
        QStringLiteral("blockquote"), QStringLiteral("body"), QStringLiteral("caption"),
        QStringLiteral("center"), QStringLiteral("dd"), QStringLiteral("details"),
        QStringLiteral("dialog"), QStringLiteral("dir"), QStringLiteral("div"),
        QStringLiteral("dl"), QStringLiteral("dt"), QStringLiteral("fieldset"),
        QStringLiteral("figcaption"), QStringLiteral("figure"), QStringLiteral("footer"),
        QStringLiteral("form"), QStringLiteral("h1"), QStringLiteral("h2"),
        QStringLiteral("h3"), QStringLiteral("h4"), QStringLiteral("h5"),
        QStringLiteral("h6"), QStringLiteral("header"), QStringLiteral("hgroup"),
        QStringLiteral("hr"), QStringLiteral("html"), QStringLiteral("legend"),
        QStringLiteral("li"), QStringLiteral("main"), QStringLiteral("menu"),
        QStringLiteral("nav"), QStringLiteral("ol"), QStringLiteral("p"),
        QStringLiteral("pre"), QStringLiteral("section"), QStringLiteral("summary"),
        QStringLiteral("table"), QStringLiteral("tbody"), QStringLiteral("td"),
        QStringLiteral("tfoot"), QStringLiteral("th"), QStringLiteral("thead"),
        QStringLiteral("tr"), QStringLiteral("ul"),
    };
    return tags;
}

bool isBlockTag(const QString& tag)
{
    return blockTags().contains(tag);
}

bool isHeadingTag(const QString& tag)
{
    return tag.size() == 2 && tag.at(0) == QLatin1Char('h')
           && tag.at(1) >= QLatin1Char('1') && tag.at(1) <= QLatin1Char('6');
}

void applyImplicitClose(std::vector<int>& stack, const std::vector<Node>& nodes, const QString& tag)
{
    if (stack.size() <= 1) {
        return;
    }
    // 未闭合的 <head> 遇到正文元素时隐式结束，避免吞掉正文
    static const QSet<QString> headAllowed = {
        QStringLiteral("head"), QStringLiteral("title"), QStringLiteral("meta"),
        QStringLiteral("link"), QStringLiteral("style"), QStringLiteral("script"),
        QStringLiteral("base"), QStringLiteral("xml"), QStringLiteral("noscript"),
    };
    if (!headAllowed.contains(tag)) {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            if (nodes[stack[k]].tag == QLatin1String("head")) {
                stack.resize(static_cast<size_t>(k));
                break;
            }
        }
    }
    if (stack.size() <= 1) {
        return;
    }

    auto topTag = [&]() -> const QString& { return nodes[stack.back()].tag; };

    auto closeWithinBoundary = [&](const QString& target, const QSet<QString>& boundaries) {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            const QString& t = nodes[stack[k]].tag;
            if (t == target) {
                stack.resize(static_cast<size_t>(k));
                return;
            }
            if (boundaries.contains(t)) {
                return;
            }
        }
    };

    if (tag == QLatin1String("p")) {
        closeWithinBoundary(QStringLiteral("p"),
                            {QStringLiteral("li"), QStringLiteral("td"), QStringLiteral("th"),
                             QStringLiteral("div"), QStringLiteral("blockquote"),
                             QStringLiteral("section"), QStringLiteral("article"),
                             QStringLiteral("body"), QStringLiteral("table"),
                             QStringLiteral("ul"), QStringLiteral("ol")});
        return;
    }
    if (isBlockTag(tag)) {
        closeWithinBoundary(QStringLiteral("p"),
                            {QStringLiteral("li"), QStringLiteral("td"), QStringLiteral("th"),
                             QStringLiteral("div"), QStringLiteral("blockquote"),
                             QStringLiteral("section"), QStringLiteral("article"),
                             QStringLiteral("body"), QStringLiteral("table"),
                             QStringLiteral("ul"), QStringLiteral("ol")});
    }
    if (tag == QLatin1String("li")) {
        closeWithinBoundary(QStringLiteral("li"),
                            {QStringLiteral("ul"), QStringLiteral("ol"), QStringLiteral("table"),
                             QStringLiteral("td"), QStringLiteral("th"),
                             QStringLiteral("blockquote"), QStringLiteral("body")});
    } else if (tag == QLatin1String("td") || tag == QLatin1String("th")) {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            const QString& t = nodes[stack[k]].tag;
            if (t == QLatin1String("td") || t == QLatin1String("th")) {
                stack.resize(static_cast<size_t>(k));
                break;
            }
            if (t == QLatin1String("tr") || t == QLatin1String("table")
                || t == QLatin1String("thead") || t == QLatin1String("tbody")
                || t == QLatin1String("tfoot")) {
                break;
            }
        }
    } else if (tag == QLatin1String("tr")) {
        closeWithinBoundary(QStringLiteral("tr"),
                            {QStringLiteral("table"), QStringLiteral("thead"),
                             QStringLiteral("tbody"), QStringLiteral("tfoot")});
    } else if (tag == QLatin1String("thead") || tag == QLatin1String("tbody")
               || tag == QLatin1String("tfoot")) {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            const QString& t = nodes[stack[k]].tag;
            if (t == QLatin1String("thead") || t == QLatin1String("tbody")
                || t == QLatin1String("tfoot")) {
                stack.resize(static_cast<size_t>(k));
                break;
            }
            if (t == QLatin1String("table")) {
                break;
            }
        }
    } else if (tag == QLatin1String("dt") || tag == QLatin1String("dd")) {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            const QString& t = nodes[stack[k]].tag;
            if (t == QLatin1String("dt") || t == QLatin1String("dd")) {
                stack.resize(static_cast<size_t>(k));
                break;
            }
            if (t == QLatin1String("dl")) {
                break;
            }
        }
    } else if (tag == QLatin1String("option")) {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            const QString& t = nodes[stack[k]].tag;
            if (t == QLatin1String("option")) {
                stack.resize(static_cast<size_t>(k));
                break;
            }
            if (t == QLatin1String("select") || t == QLatin1String("optgroup")
                || t == QLatin1String("datalist")) {
                break;
            }
        }
    }
    Q_UNUSED(topTag);
}

bool parseAttributes(const QString& html, int& pos, QHash<QString, QString>& attrs, bool* selfClosing)
{
    const int n = html.size();
    *selfClosing = false;
    while (pos < n) {
        while (pos < n && isHtmlSpace(html.at(pos))) {
            ++pos;
        }
        if (pos >= n) {
            return false;
        }
        const QChar c = html.at(pos);
        if (c == QLatin1Char('>')) {
            ++pos;
            return true;
        }
        if (c == QLatin1Char('/') && pos + 1 < n && html.at(pos + 1) == QLatin1Char('>')) {
            *selfClosing = true;
            pos += 2;
            return true;
        }
        const int nameStart = pos;
        while (pos < n) {
            const QChar ch = html.at(pos);
            if (isHtmlSpace(ch) || ch == QLatin1Char('=') || ch == QLatin1Char('>')
                || ch == QLatin1Char('/')) {
                break;
            }
            ++pos;
        }
        if (nameStart == pos) {
            // 跳过无法识别的字符（例如多余的 '/'）
            if (html.at(pos) == QLatin1Char('/') && pos + 1 < n
                && html.at(pos + 1) != QLatin1Char('>')) {
                ++pos;
                continue;
            }
            ++pos;
            continue;
        }
        const QString name = html.mid(nameStart, pos - nameStart).toLower();
        while (pos < n && isHtmlSpace(html.at(pos))) {
            ++pos;
        }
        QString value;
        if (pos < n && html.at(pos) == QLatin1Char('=')) {
            ++pos;
            while (pos < n && isHtmlSpace(html.at(pos))) {
                ++pos;
            }
            if (pos < n && (html.at(pos) == QLatin1Char('"') || html.at(pos) == QLatin1Char('\''))) {
                const QChar quote = html.at(pos);
                ++pos;
                const int valueStart = pos;
                while (pos < n && html.at(pos) != quote) {
                    ++pos;
                }
                value = decodeHtmlEntities(html.mid(valueStart, pos - valueStart));
                if (pos < n) {
                    ++pos;
                }
            } else {
                const int valueStart = pos;
                while (pos < n && !isHtmlSpace(html.at(pos)) && html.at(pos) != QLatin1Char('>')) {
                    ++pos;
                }
                value = decodeHtmlEntities(html.mid(valueStart, pos - valueStart));
            }
        }
        if (!attrs.contains(name)) {
            attrs.insert(name, value);
        }
    }
    return false;
}

void appendTextNode(HtmlDocument& doc, std::vector<int>& stack, const QString& text)
{
    if (text.isEmpty()) {
        return;
    }
    int parent = stack.back();
    if (!doc.nodes[parent].children.empty()) {
        const int last = doc.nodes[parent].children.back();
        if (doc.nodes[last].type == NodeType::Text) {
            doc.nodes[last].text += text;
            return;
        }
    }
    Node node;
    node.type = NodeType::Text;
    node.text = text;
    const int idx = static_cast<int>(doc.nodes.size());
    doc.nodes.push_back(std::move(node));
    doc.nodes[parent].children.push_back(idx);
}

void parseHtml(const QString& html, HtmlDocument& doc)
{
    doc.nodes.clear();
    Node root;
    root.type = NodeType::Element;
    root.tag = QStringLiteral("#root");
    doc.nodes.push_back(std::move(root));
    doc.root = 0;

    std::vector<int> stack;
    stack.push_back(doc.root);
    const int n = html.size();
    int i = 0;

    auto currentIsHead = [&]() {
        for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
            if (doc.nodes[stack[k]].tag == QLatin1String("head")) {
                return true;
            }
            if (isBlockTag(doc.nodes[stack[k]].tag)) {
                break;
            }
        }
        return false;
    };

    while (i < n) {
        const QChar c = html.at(i);
        if (c != QLatin1Char('<')) {
            const int next = html.indexOf(QLatin1Char('<'), i);
            const int end = next < 0 ? n : next;
            QString raw = html.mid(i, end - i);
            QString decoded = decodeHtmlEntities(raw);
            if (currentIsHead() && !isBlankText(decoded)) {
                // 缺失 </head> 时，正文文本出现即结束 head
                for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
                    if (doc.nodes[stack[k]].tag == QLatin1String("head")) {
                        stack.resize(static_cast<size_t>(k));
                        break;
                    }
                }
            }
            const int parent = stack.back();
            if (!doc.nodes[parent].children.empty()
                && doc.nodes[doc.nodes[parent].children.back()].type == NodeType::Text) {
                doc.nodes[doc.nodes[parent].children.back()].text += decoded;
            } else if (!decoded.isEmpty()) {
                appendTextNode(doc, stack, decoded);
            }
            i = end;
            continue;
        }

        // 注释（含 Word 条件注释）整段丢弃
        if (html.mid(i, 4) == QLatin1String("<!--")) {
            const int end = html.indexOf(QStringLiteral("-->"), i + 4);
            i = end < 0 ? n : end + 3;
            continue;
        }
        // CDATA：按原始文本保留
        if (html.mid(i, 9).compare(QStringLiteral("<![CDATA["), Qt::CaseInsensitive) == 0) {
            const int end = html.indexOf(QStringLiteral("]]>"), i + 9);
            const QString content = end < 0 ? html.mid(i + 9) : html.mid(i + 9, end - (i + 9));
            if (!content.isEmpty()) {
                appendTextNode(doc, stack, content);
            }
            i = end < 0 ? n : end + 3;
            continue;
        }
        // DOCTYPE / <![if ...]> / <?xml ...?> 等声明与处理指令
        if (i + 1 < n && (html.at(i + 1) == QLatin1Char('!') || html.at(i + 1) == QLatin1Char('?'))) {
            int end = html.indexOf(QLatin1Char('>'), i + 2);
            if (html.at(i + 1) == QLatin1Char('?')) {
                const int piEnd = html.indexOf(QStringLiteral("?>"), i + 2);
                if (piEnd >= 0) {
                    end = piEnd + 1;
                }
            }
            i = end < 0 ? n : end + 1;
            continue;
        }
        // 结束标签
        if (i + 1 < n && html.at(i + 1) == QLatin1Char('/')) {
            int p = i + 2;
            while (p < n && isHtmlSpace(html.at(p))) {
                ++p;
            }
            const int nameStart = p;
            while (p < n && isTagNameChar(html.at(p))) {
                ++p;
            }
            if (nameStart == p) {
                appendTextNode(doc, stack, QStringLiteral("<"));
                ++i;
                continue;
            }
            const QString tag = html.mid(nameStart, p - nameStart).toLower();
            const int gt = html.indexOf(QLatin1Char('>'), p);
            i = gt < 0 ? n : gt + 1;
            if (!isVoidTag(tag)) {
                for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
                    if (doc.nodes[stack[k]].tag == tag) {
                        stack.resize(static_cast<size_t>(k));
                        break;
                    }
                }
            }
            continue;
        }
        // 开始标签
        if (i + 1 >= n || !isTagNameStart(html.at(i + 1))) {
            appendTextNode(doc, stack, QStringLiteral("<"));
            ++i;
            continue;
        }
        int p = i + 1;
        const int nameStart = p;
        while (p < n && isTagNameChar(html.at(p))) {
            ++p;
        }
        const QString tag = html.mid(nameStart, p - nameStart).toLower();
        QHash<QString, QString> attrs;
        bool selfClosing = false;
        const bool closed = parseAttributes(html, p, attrs, &selfClosing);
        if (!closed) {
            appendTextNode(doc, stack, QStringLiteral("<"));
            ++i;
            continue;
        }
        i = p;

        // script/style/title/xml 等整段跳过（内容不参与转换）
        if (isRawSkipTag(tag) && !selfClosing) {
            const QString closeSeq = QStringLiteral("</") + tag;
            const int closePos = html.indexOf(closeSeq, i, Qt::CaseInsensitive);
            if (closePos < 0) {
                i = n;
            } else {
                const int gt = html.indexOf(QLatin1Char('>'), closePos + closeSeq.size());
                i = gt < 0 ? n : gt + 1;
            }
            continue;
        }

        applyImplicitClose(stack, doc.nodes, tag);

        const int parent = stack.back();
        Node node;
        node.type = NodeType::Element;
        node.tag = tag;
        node.attrs = attrs;
        const int idx = static_cast<int>(doc.nodes.size());
        doc.nodes.push_back(std::move(node));
        doc.nodes[parent].children.push_back(idx);

        if (isVoidTag(tag) || selfClosing) {
            continue;
        }
        if (static_cast<int>(stack.size()) < kMaxHtmlDepth) {
            stack.push_back(idx);
        }
        // 超过深度上限时忽略该层容器（内容仍归属当前节点），避免深嵌套栈溢出
    }
}

// ---------------------------------------------------------------------------
// DOM -> Markdown
// ---------------------------------------------------------------------------

const QSet<QString>& renderSkipTags()
{
    static const QSet<QString> tags = {
        QStringLiteral("script"), QStringLiteral("style"), QStringLiteral("head"),
        QStringLiteral("title"), QStringLiteral("xml"), QStringLiteral("noscript"),
        QStringLiteral("template"), QStringLiteral("meta"), QStringLiteral("link"),
        QStringLiteral("base"), QStringLiteral("col"), QStringLiteral("colgroup"),
        QStringLiteral("input"), QStringLiteral("source"), QStringLiteral("track"),
        QStringLiteral("param"), QStringLiteral("embed"), QStringLiteral("area"),
    };
    return tags;
}

bool isDangerousUrl(const QString& url)
{
    QString compact;
    compact.reserve(url.size());
    for (const QChar c : url) {
        if (c.isSpace() || (c.unicode() < 0x20 || c.unicode() == 0x7F)) {
            continue;
        }
        compact += c.toLower();
    }
    return compact.startsWith(QLatin1String("javascript:"))
           || compact.startsWith(QLatin1String("vbscript:"))
           || compact.startsWith(QLatin1String("data:text/html"));
}

QString formatLinkDestination(const QString& rawUrl)
{
    QString url = rawUrl.trimmed();
    bool needsAngle = false;
    for (const QChar c : url) {
        if (c.isSpace() || c == QLatin1Char('(') || c == QLatin1Char(')')
            || c == QLatin1Char('<') || c == QLatin1Char('>')) {
            needsAngle = true;
            break;
        }
    }
    if (needsAngle) {
        QString inner = url;
        inner.replace(QLatin1Char('<'), QStringLiteral("\\<"));
        inner.replace(QLatin1Char('>'), QStringLiteral("\\>"));
        inner.replace(QLatin1Char('\n'), QLatin1Char(' '));
        return QStringLiteral("<") + inner + QStringLiteral(">");
    }
    return url;
}

QString escapeLinkTitle(QString title)
{
    title.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    title.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    title.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return title;
}

QString escapeImageAlt(const QString& rawAlt)
{
    QString alt = rawAlt;
    alt.replace(QChar(0x00A0), QLatin1Char(' '));
    alt = alt.simplified();
    QString out;
    out.reserve(alt.size() + 8);
    for (const QChar c : alt) {
        if (c == QLatin1Char('\\') || c == QLatin1Char('[') || c == QLatin1Char(']')) {
            out += QLatin1Char('\\');
        }
        out += c;
    }
    return out;
}

QString escapeTablePipes(const QString& text)
{
    QString out;
    out.reserve(text.size() + 8);
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('|')) {
            int backslashes = 0;
            for (int j = i - 1; j >= 0 && text.at(j) == QLatin1Char('\\'); --j) {
                ++backslashes;
            }
            if ((backslashes % 2) == 0) {
                out += QLatin1Char('\\');
            }
        }
        out += c;
    }
    return out;
}

QString protectLineStart(const QString& line)
{
    int i = 0;
    while (i < line.size() && (line.at(i) == QLatin1Char(' ') || line.at(i) == QLatin1Char('\t'))) {
        ++i;
    }
    if (i >= line.size()) {
        return line;
    }
    QString out = line;
    const QChar c = line.at(i);
    if (c == QLatin1Char('#') || c == QLatin1Char('>')) {
        out.insert(i, QLatin1Char('\\'));
        return out;
    }
    if (c == QLatin1Char('-') || c == QLatin1Char('+') || c == QLatin1Char('*')) {
        if (i + 1 < line.size() && line.at(i + 1).isSpace()) {
            out.insert(i, QLatin1Char('\\'));
            return out;
        }
        if (c == QLatin1Char('-') || c == QLatin1Char('*')) {
            // 仅当整行由至少 3 个同一标记（可带空格）组成时才视为分割线，避免误伤 ***粗斜体*** 等
            int count = 0;
            bool onlyMarkers = true;
            for (int q = i; q < line.size(); ++q) {
                const QChar ch = line.at(q);
                if (ch == c) {
                    ++count;
                } else if (!ch.isSpace()) {
                    onlyMarkers = false;
                    break;
                }
            }
            if (onlyMarkers && count >= 3) {
                out.insert(i, QLatin1Char('\\'));
                return out;
            }
        }
    }
    if (c.isDigit()) {
        int j = i;
        while (j < line.size() && line.at(j).isDigit()) {
            ++j;
        }
        if (j < line.size() && (line.at(j) == QLatin1Char('.') || line.at(j) == QLatin1Char(')'))
            && j + 1 < line.size() && line.at(j + 1).isSpace()) {
            out.insert(j, QLatin1Char('\\'));
            return out;
        }
    }
    return out;
}

QString finalizeParagraph(const QString& raw)
{
    int start = 0;
    int end = raw.size();
    while (start < end && raw.at(start).isSpace()) {
        ++start;
    }
    while (end > start && raw.at(end - 1).isSpace()) {
        --end;
    }
    QString body = raw.mid(start, end - start);
    if (body.isEmpty() || isBlankText(body)) {
        return QString();
    }
    QStringList lines = body.split(QLatin1Char('\n'));
    QString out;
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (!line.isEmpty()) {
            line = protectLineStart(line);
        }
        if (i > 0) {
            out += (lines.at(i - 1).isEmpty() ? QStringLiteral("\n") : QStringLiteral("  \n"));
        }
        out += line;
    }
    return out;
}

void appendInlinePart(QString& out, const QString& part)
{
    if (part.isEmpty()) {
        return;
    }
    if (part == QLatin1String("\n")) {
        while (out.endsWith(QLatin1Char(' '))) {
            out.chop(1);
        }
        out += QLatin1Char('\n');
        return;
    }
    if (out.isEmpty() || out.endsWith(QLatin1Char('\n'))) {
        if (part.trimmed().isEmpty()) {
            return;
        }
        out += part;
        return;
    }
    if (out.endsWith(QLatin1Char(' ')) && part.startsWith(QLatin1Char(' '))) {
        out += part.mid(1);
        return;
    }
    out += part;
}

QString wrapInlineEmphasis(const QString& open, const QString& close, const QString& content)
{
    int start = 0;
    int end = content.size();
    while (start < end && content.at(start) == QLatin1Char(' ')) {
        ++start;
    }
    while (end > start && content.at(end - 1) == QLatin1Char(' ')) {
        --end;
    }
    const QString core = content.mid(start, end - start);
    if (core.isEmpty()) {
        return content;
    }
    return content.left(start) + open + core + close + content.mid(end);
}

QString applyInlineStyleEmphasis(const QHash<QString, QString>& attrs, const QString& content)
{
    if (content.trimmed().isEmpty()) {
        return content;
    }
    const QString style = attrs.value(QStringLiteral("style")).toLower();
    if (style.isEmpty()) {
        return content;
    }
    bool bold = false;
    bool italic = false;
    bool strike = false;
    const QStringList decls = style.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString& decl : decls) {
        const int colon = decl.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString prop = decl.left(colon).trimmed();
        const QString val = decl.mid(colon + 1).trimmed();
        if (prop == QLatin1String("font-weight") || prop == QLatin1String("mso-bidi-font-weight")) {
            if (val.contains(QLatin1String("bold"))) {
                bold = true;
            } else {
                bool ok = false;
                const int weight = val.toInt(&ok);
                if (ok) {
                    bold = weight >= 600;
                } else if (val == QLatin1String("normal") || val == QLatin1String("lighter")) {
                    bold = false;
                }
            }
        } else if (prop == QLatin1String("font-style")
                   || prop == QLatin1String("mso-bidi-font-style")) {
            italic = val.contains(QLatin1String("italic")) || val.contains(QLatin1String("oblique"));
        } else if (prop == QLatin1String("text-decoration")
                   || prop == QLatin1String("text-decoration-line")) {
            if (val.contains(QLatin1String("line-through"))) {
                strike = true;
            }
        }
    }
    QString out = content;
    if (bold) {
        out = wrapInlineEmphasis(QStringLiteral("**"), QStringLiteral("**"), out);
    }
    if (italic) {
        out = wrapInlineEmphasis(QStringLiteral("*"), QStringLiteral("*"), out);
    }
    if (strike) {
        out = wrapInlineEmphasis(QStringLiteral("~~"), QStringLiteral("~~"), out);
    }
    return out;
}

QString inlineCodeMarkdown(const QString& rawCode)
{
    QString code = collapseHtmlWhitespace(rawCode);
    if (code.isEmpty()) {
        return QString();
    }
    int maxRun = 0;
    int run = 0;
    for (const QChar c : code) {
        if (c == QLatin1Char('`')) {
            ++run;
            maxRun = qMax(maxRun, run);
        } else {
            run = 0;
        }
    }
    const int fenceLen = qMax(1, maxRun + 1);
    const QString fence(fenceLen, QLatin1Char('`'));
    bool pad = false;
    if (code.startsWith(QLatin1Char('`')) || code.endsWith(QLatin1Char('`'))
        || (code.startsWith(QLatin1Char(' ')) && code.endsWith(QLatin1Char(' ')))) {
        pad = true;
    }
    return fence + (pad ? QStringLiteral(" ") : QString()) + code
           + (pad ? QStringLiteral(" ") : QString()) + fence;
}

QString indentMultiline(const QString& text, int spaces)
{
    const QString prefix(spaces, QLatin1Char(' '));
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString& line : lines) {
        line = prefix + line;
    }
    return lines.join(QLatin1Char('\n'));
}

struct TableCellSpec {
    int nodeIdx = -1;
    int colspan = 1;
    int rowspan = 1;
    bool header = false;
};

struct TableRowSpec {
    QVector<TableCellSpec> cells;
    bool headerRow = false;
};

struct ItemBlock {
    QString text;
    bool isList = false;
};

class MarkdownRenderer
{
public:
    MarkdownRenderer(const HtmlDocument& doc, const HtmlToMarkdownOptions& options)
        : doc_(doc), options_(options)
    {
    }

    QString renderRoot() const
    {
        return collectBlocks(doc_.root).join(QStringLiteral("\n\n"));
    }

private:
    const HtmlDocument& doc_;
    const HtmlToMarkdownOptions& options_;

    bool isSkipped(const Node& node) const
    {
        if (node.type != NodeType::Element) {
            return false;
        }
        if (renderSkipTags().contains(node.tag)) {
            return true;
        }
        const QString style = node.attrs.value(QStringLiteral("style")).toLower();
        if (style.contains(QLatin1String("mso-list:ignore"))) {
            return true;
        }
        return false;
    }

    QHash<QString, QString> nodeAttrs(int idx) const
    {
        return doc_.nodes[idx].attrs;
    }

    QString collectText(int idx) const
    {
        const Node& node = doc_.nodes[idx];
        if (node.type == NodeType::Text) {
            return node.text;
        }
        if (isSkipped(node)) {
            return QString();
        }
        if (node.tag == QLatin1String("br")) {
            return QStringLiteral(" ");
        }
        QString out;
        for (const int child : node.children) {
            out += collectText(child);
        }
        return out;
    }

    QString extractPreText(int idx) const
    {
        const Node& node = doc_.nodes[idx];
        if (node.type == NodeType::Text) {
            return node.text;
        }
        if (isSkipped(node)) {
            return QString();
        }
        if (node.tag == QLatin1String("br")) {
            return QStringLiteral("\n");
        }
        QString out;
        for (const int child : node.children) {
            out += extractPreText(child);
        }
        return out;
    }

    QString detectCodeLanguage(const Node& node) const
    {
        const auto extractFromAttrs = [](const QHash<QString, QString>& attrs) -> QString {
            const QString cls = attrs.value(QStringLiteral("class"));
            const QStringList tokens = cls.split(QRegularExpression(QStringLiteral("\\s+")),
                                                 Qt::SkipEmptyParts);
            for (const QString& token : tokens) {
                QString lang = token;
                if (lang.startsWith(QLatin1String("language-"), Qt::CaseInsensitive)) {
                    lang = lang.mid(9);
                } else if (lang.startsWith(QLatin1String("lang-"), Qt::CaseInsensitive)) {
                    lang = lang.mid(5);
                } else {
                    continue;
                }
                QString clean;
                for (const QChar c : lang) {
                    if (c.isLetterOrNumber() || c == QLatin1Char('+') || c == QLatin1Char('-')
                        || c == QLatin1Char('_') || c == QLatin1Char('#') || c == QLatin1Char('.')) {
                        clean += c;
                    }
                }
                if (!clean.isEmpty()) {
                    return clean.left(32);
                }
            }
            return QString();
        };
        QString lang = extractFromAttrs(node.attrs);
        if (!lang.isEmpty()) {
            return lang;
        }
        for (const int child : node.children) {
            const Node& cn = doc_.nodes[child];
            if (cn.type == NodeType::Element && cn.tag == QLatin1String("code")) {
                lang = extractFromAttrs(cn.attrs);
                if (!lang.isEmpty()) {
                    return lang;
                }
            }
        }
        return QString();
    }

    QString renderCodeBlock(int idx) const
    {
        const Node& node = doc_.nodes[idx];
        QString content = normalizeNewlines(extractPreText(idx));
        if (content.startsWith(QLatin1Char('\n'))) {
            content.remove(0, 1);
        }
        content.replace(QChar(0x00A0), QLatin1Char(' '));
        const QString lang = detectCodeLanguage(node);
        if (content.trimmed().isEmpty() && lang.isEmpty()) {
            return QString();
        }
        int maxRun = 0;
        int run = 0;
        for (const QChar c : content) {
            if (c == QLatin1Char('`')) {
                ++run;
                maxRun = qMax(maxRun, run);
            } else {
                run = 0;
            }
        }
        const int fenceLen = qMax(3, maxRun + 1);
        const QString fence(fenceLen, QLatin1Char('`'));
        QString out = fence + lang + QLatin1Char('\n');
        out += content;
        if (!content.endsWith(QLatin1Char('\n'))) {
            out += QLatin1Char('\n');
        }
        out += fence;
        return out;
    }

    QString renderImageFrom(const QString& rawSrc, const QString& rawAlt, const QString& rawTitle) const
    {
        const QString src = rawSrc.trimmed();
        const QString alt = escapeImageAlt(rawAlt);
        if (!options_.preserveImages || src.isEmpty() || isDangerousUrl(src)) {
            return alt;
        }
        QString out = QStringLiteral("![") + alt + QStringLiteral("](")
                      + formatLinkDestination(src);
        const QString title = rawTitle.trimmed();
        if (!title.isEmpty()) {
            out += QStringLiteral(" \"") + escapeLinkTitle(title) + QStringLiteral("\"");
        }
        out += QLatin1Char(')');
        return out;
    }

    QString renderImage(const Node& node) const
    {
        return renderImageFrom(node.attrs.value(QStringLiteral("src")),
                               node.attrs.value(QStringLiteral("alt")),
                               node.attrs.value(QStringLiteral("title")));
    }

    QString renderLink(int idx, bool inCell) const
    {
        const Node& node = doc_.nodes[idx];
        const QString text = renderInlineChildren(idx, inCell);
        const QString href = node.attrs.value(QStringLiteral("href")).trimmed();
        if (!options_.preserveLinks || href.isEmpty() || isDangerousUrl(href)) {
            return text;
        }
        int start = 0;
        int end = text.size();
        while (start < end && text.at(start) == QLatin1Char(' ')) {
            ++start;
        }
        while (end > start && text.at(end - 1) == QLatin1Char(' ')) {
            --end;
        }
        if (start >= end) {
            if (href.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
                || href.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
                || href.startsWith(QLatin1String("mailto:"), Qt::CaseInsensitive)) {
                return QStringLiteral("<") + href + QStringLiteral(">");
            }
            return QString();
        }
        const QString core = text.mid(start, end - start);
        const QString title = node.attrs.value(QStringLiteral("title")).trimmed();
        QString out = QStringLiteral("[") + core + QStringLiteral("](")
                      + formatLinkDestination(href);
        if (!title.isEmpty()) {
            out += QStringLiteral(" \"") + escapeLinkTitle(title) + QStringLiteral("\"");
        }
        out += QLatin1Char(')');
        return text.left(start) + out + text.mid(end);
    }

    QString renderInlineNode(int idx, bool inCell) const
    {
        const Node& node = doc_.nodes[idx];
        if (node.type == NodeType::Text) {
            const QString normalized = normalizeInlineText(node.text);
            if (normalized.isEmpty()) {
                return QString();
            }
            return options_.escapeMarkdown ? escapeMarkdownText(normalized) : normalized;
        }
        if (isSkipped(node)) {
            return QString();
        }
        const QString& tag = node.tag;
        if (tag == QLatin1String("br")) {
            return inCell ? QStringLiteral("<br>") : QStringLiteral("\n");
        }
        if (tag == QLatin1String("img")) {
            return renderImage(node);
        }
        if (tag == QLatin1String("v:imagedata")) {
            return renderImageFrom(node.attrs.value(QStringLiteral("src")),
                                   node.attrs.value(QStringLiteral("o:title")),
                                   node.attrs.value(QStringLiteral("title")));
        }
        if (tag == QLatin1String("code")) {
            return inlineCodeMarkdown(collectText(idx));
        }
        if (tag == QLatin1String("b") || tag == QLatin1String("strong")) {
            return wrapInlineEmphasis(QStringLiteral("**"), QStringLiteral("**"),
                                      renderInlineChildren(idx, inCell));
        }
        if (tag == QLatin1String("i") || tag == QLatin1String("em")) {
            return wrapInlineEmphasis(QStringLiteral("*"), QStringLiteral("*"),
                                      renderInlineChildren(idx, inCell));
        }
        if (tag == QLatin1String("s") || tag == QLatin1String("strike")
            || tag == QLatin1String("del")) {
            return wrapInlineEmphasis(QStringLiteral("~~"), QStringLiteral("~~"),
                                      renderInlineChildren(idx, inCell));
        }
        if (tag == QLatin1String("a")) {
            return renderLink(idx, inCell);
        }
        if (tag == QLatin1String("pre")) {
            if (inCell) {
                QString code = normalizeNewlines(extractPreText(idx));
                if (code.startsWith(QLatin1Char('\n'))) {
                    code.remove(0, 1);
                }
                code.replace(QChar(0x00A0), QLatin1Char(' '));
                if (options_.escapeMarkdown) {
                    code = escapeMarkdownText(code);
                }
                code.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
                return code;
            }
            return renderCodeBlock(idx);
        }
        if (tag == QLatin1String("ul") || tag == QLatin1String("ol")) {
            if (inCell) {
                QStringList items;
                for (const int child : node.children) {
                    const Node& cn = doc_.nodes[child];
                    if (cn.type == NodeType::Element && cn.tag == QLatin1String("li")) {
                        const QString item = renderInlineChildren(child, true).trimmed();
                        if (!item.isEmpty()) {
                            items.append(item);
                        }
                    } else if (cn.type == NodeType::Text && !isBlankText(cn.text)) {
                        items.append(renderInlineNode(child, true).trimmed());
                    }
                }
                return items.join(QStringLiteral("<br>"));
            }
            return renderList(idx);
        }
        if (tag == QLatin1String("table")) {
            return inCell ? flattenTableText(idx) : renderTable(idx);
        }
        if (tag == QLatin1String("hr")) {
            return QString();
        }
        // 其余行内/未知标签透明保留内容（支持 span/font/u/ins/sub/sup/q/abbr/kbd/mark 等降级）
        return applyInlineStyleEmphasis(node.attrs, renderInlineChildren(idx, inCell));
    }

    QString renderInlineChildren(int idx, bool inCell) const
    {
        QString out;
        const Node& node = doc_.nodes[idx];
        for (const int child : node.children) {
            const Node& cn = doc_.nodes[child];
            if (cn.type == NodeType::Element && isSkipped(cn)) {
                continue;
            }
            appendInlinePart(out, renderInlineNode(child, inCell));
        }
        return out;
    }

    bool isWordListParagraph(const Node& node) const
    {
        if (node.type != NodeType::Element || node.tag != QLatin1String("p")) {
            return false;
        }
        const QString style = node.attrs.value(QStringLiteral("style")).toLower();
        return style.contains(QLatin1String("mso-list:"))
               && !style.contains(QLatin1String("mso-list:ignore"));
    }

    QString renderWordListParagraph(int idx) const
    {
        const Node& node = doc_.nodes[idx];
        int level = 1;
        const QString style = node.attrs.value(QStringLiteral("style"));
        const QRegularExpression levelRe(QStringLiteral("\\blevel(\\d+)"),
                                         QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch m = levelRe.match(style);
        if (m.hasMatch()) {
            level = qBound(1, m.captured(1).toInt(), 9);
        }
        QString content = finalizeParagraph(renderInlineChildren(idx, false));
        content.replace(QStringLiteral("  \n"), QStringLiteral(" "));
        content.replace(QLatin1Char('\n'), QLatin1Char(' '));
        content = content.simplified();
        if (content.isEmpty()) {
            return QString();
        }
        QString indent(4 * (level - 1), QLatin1Char(' '));
        return indent + QStringLiteral("- ") + content;
    }

    QString renderList(int idx) const
    {
        const Node& list = doc_.nodes[idx];
        const bool ordered = list.tag == QLatin1String("ol");
        int number = 1;
        if (ordered) {
            bool ok = false;
            const int start = list.attrs.value(QStringLiteral("start")).trimmed().toInt(&ok);
            if (ok) {
                number = qMax(0, start);
            }
        }
        QStringList items;
        for (const int child : list.children) {
            const Node& cn = doc_.nodes[child];
            if (cn.type == NodeType::Text) {
                if (isBlankText(cn.text)) {
                    continue;
                }
                const QString content = finalizeParagraph(renderInlineNode(child, false));
                if (!content.isEmpty()) {
                    const QString marker = ordered ? QString::number(number) + QStringLiteral(". ")
                                                   : QStringLiteral("- ");
                    items.append(marker + content);
                    if (ordered) {
                        ++number;
                    }
                }
                continue;
            }
            if (isSkipped(cn)) {
                continue;
            }
            if (cn.tag == QLatin1String("li")) {
                if (ordered) {
                    bool ok = false;
                    const int value = cn.attrs.value(QStringLiteral("value")).trimmed().toInt(&ok);
                    if (ok) {
                        number = qMax(0, value);
                    }
                }
                const QString item = renderListItem(child, ordered, number);
                if (!item.isEmpty()) {
                    items.append(item);
                    if (ordered) {
                        ++number;
                    }
                }
            } else if (cn.tag == QLatin1String("ul") || cn.tag == QLatin1String("ol")) {
                const QString nested = renderList(child);
                if (!nested.trimmed().isEmpty()) {
                    items.append(indentMultiline(nested, 4));
                }
            } else {
                QString content = renderBlockElement(child);
                if (content.trimmed().isEmpty()) {
                    content = finalizeParagraph(renderInlineChildren(child, false));
                }
                if (!content.trimmed().isEmpty()) {
                    const QString marker = ordered ? QString::number(number) + QStringLiteral(". ")
                                                   : QStringLiteral("- ");
                    items.append(marker + content);
                    if (ordered) {
                        ++number;
                    }
                }
            }
        }
        return items.join(QLatin1Char('\n'));
    }

    QString renderListItem(int liIdx, bool ordered, int number) const
    {
        const Node& li = doc_.nodes[liIdx];
        QVector<ItemBlock> blocks;
        QString inlineBuf;
        auto flushInline = [&]() {
            if (inlineBuf.isEmpty()) {
                return;
            }
            const QString para = finalizeParagraph(inlineBuf);
            inlineBuf.clear();
            if (!para.isEmpty()) {
                blocks.append({para, false});
            }
        };
        for (const int child : li.children) {
            const Node& cn = doc_.nodes[child];
            if (cn.type == NodeType::Text) {
                const QString part = renderInlineNode(child, false);
                if (inlineBuf.isEmpty()) {
                    if (!part.trimmed().isEmpty()) {
                        appendInlinePart(inlineBuf, part);
                    }
                } else {
                    appendInlinePart(inlineBuf, part);
                }
                continue;
            }
            if (isSkipped(cn)) {
                continue;
            }
            if (cn.tag == QLatin1String("ul") || cn.tag == QLatin1String("ol")) {
                flushInline();
                const QString nested = renderList(child);
                if (!nested.trimmed().isEmpty()) {
                    blocks.append({nested, true});
                }
                continue;
            }
            if (isBlockTag(cn.tag)) {
                flushInline();
                QString block;
                if (cn.tag == QLatin1String("p") || cn.tag == QLatin1String("div")
                    || cn.tag == QLatin1String("section") || cn.tag == QLatin1String("center")
                    || cn.tag == QLatin1String("summary") || cn.tag == QLatin1String("figcaption")
                    || cn.tag == QLatin1String("dt") || cn.tag == QLatin1String("dd")) {
                    block = renderBlockElement(child);
                } else {
                    block = renderBlockElement(child);
                }
                if (!block.trimmed().isEmpty()) {
                    blocks.append({block, false});
                }
                continue;
            }
            appendInlinePart(inlineBuf, renderInlineNode(child, false));
        }
        flushInline();
        if (blocks.isEmpty()) {
            return QString();
        }
        const QString marker = ordered ? QString::number(number) + QStringLiteral(". ")
                                       : QStringLiteral("- ");
        const int contentIndent = marker.size();
        QString out;
        for (int bi = 0; bi < blocks.size(); ++bi) {
            const ItemBlock& block = blocks.at(bi);
            if (bi == 0) {
                if (block.isList) {
                    out = marker.trimmed();
                    out += QLatin1Char('\n') + indentMultiline(block.text, 4);
                } else {
                    const QStringList lines = block.text.split(QLatin1Char('\n'));
                    out = marker + lines.value(0);
                    for (int k = 1; k < lines.size(); ++k) {
                        out += QLatin1Char('\n') + QString(contentIndent, QLatin1Char(' ')) + lines.at(k);
                    }
                }
            } else if (block.isList) {
                out += QLatin1Char('\n') + indentMultiline(block.text, 4);
            } else {
                out += QStringLiteral("\n\n") + indentMultiline(block.text, 4);
            }
        }
        return out;
    }

    void collectTableRows(int containerIdx, bool inThead, QVector<TableRowSpec>& rows) const
    {
        const Node& container = doc_.nodes[containerIdx];
        for (const int child : container.children) {
            const Node& node = doc_.nodes[child];
            if (node.type != NodeType::Element || isSkipped(node)) {
                continue;
            }
            if (node.tag == QLatin1String("tr")) {
                TableRowSpec row;
                row.headerRow = inThead;
                for (const int cellIdx : node.children) {
                    const Node& cell = doc_.nodes[cellIdx];
                    if (cell.type != NodeType::Element || isSkipped(cell)) {
                        continue;
                    }
                    if (cell.tag != QLatin1String("td") && cell.tag != QLatin1String("th")) {
                        continue;
                    }
                    TableCellSpec spec;
                    spec.nodeIdx = cellIdx;
                    spec.header = cell.tag == QLatin1String("th");
                    bool ok = false;
                    const int colspan = cell.attrs.value(QStringLiteral("colspan")).trimmed().toInt(&ok);
                    spec.colspan = (ok && colspan > 0) ? qMin(colspan, 1000) : 1;
                    ok = false;
                    const int rowspan = cell.attrs.value(QStringLiteral("rowspan")).trimmed().toInt(&ok);
                    spec.rowspan = (ok && rowspan > 0) ? qMin(rowspan, 1000) : 1;
                    if (spec.header) {
                        row.headerRow = true;
                    }
                    row.cells.append(spec);
                }
                if (!row.cells.isEmpty()) {
                    rows.append(row);
                }
            } else if (node.tag == QLatin1String("thead") || node.tag == QLatin1String("tbody")
                       || node.tag == QLatin1String("tfoot")) {
                collectTableRows(child, node.tag == QLatin1String("thead"), rows);
            }
        }
    }

    QString flattenTableText(int tableIdx) const
    {
        QVector<TableRowSpec> rows;
        collectTableRows(tableIdx, false, rows);
        QStringList rowTexts;
        for (const TableRowSpec& row : rows) {
            QStringList cellTexts;
            for (const TableCellSpec& cell : row.cells) {
                QStringList pieces;
                collectCellPieces(cell.nodeIdx, pieces);
                QStringList cleaned;
                for (QString piece : pieces) {
                    piece = piece.trimmed();
                    if (!piece.isEmpty()) {
                        cleaned.append(piece);
                    }
                }
                cellTexts.append(cleaned.join(QStringLiteral(" ")));
            }
            const QString text = cellTexts.join(QStringLiteral(" / ")).trimmed();
            if (!text.isEmpty()) {
                rowTexts.append(text);
            }
        }
        return rowTexts.join(QStringLiteral("; "));
    }

    QString renderTable(int idx) const
    {
        const Node& table = doc_.nodes[idx];
        QString caption;
        for (const int child : table.children) {
            const Node& cn = doc_.nodes[child];
            if (cn.type == NodeType::Element && cn.tag == QLatin1String("caption")) {
                caption = finalizeParagraph(renderInlineChildren(child, false));
                break;
            }
        }

        QVector<TableRowSpec> rows;
        collectTableRows(idx, false, rows);
        if (rows.isEmpty()) {
            return caption;
        }

        int headerIdx = -1;
        for (int i = 0; i < rows.size(); ++i) {
            bool hasTh = false;
            for (const TableCellSpec& cell : rows.at(i).cells) {
                if (cell.header) {
                    hasTh = true;
                    break;
                }
            }
            if (rows.at(i).headerRow || hasTh) {
                headerIdx = i;
                break;
            }
        }

        QVector<QVector<QString>> grid;
        QHash<int, int> occupiedUntil;
        int maxCols = 0;
        for (int r = 0; r < rows.size(); ++r) {
            const TableRowSpec& row = rows.at(r);
            QVector<QString> cells;
            auto ensureSize = [&cells](int size) {
                while (cells.size() < size) {
                    cells.append(QString());
                }
            };
            int col = 0;
            for (const TableCellSpec& spec : row.cells) {
                while (occupiedUntil.value(col, 0) > r) {
                    ++col;
                }
                ensureSize(col + spec.colspan);
                cells[col] = spec.nodeIdx >= 0 ? renderTableCell(spec.nodeIdx) : QString();
                for (int k = 1; k < spec.colspan; ++k) {
                    cells[col + k] = QString();
                }
                if (spec.rowspan > 1) {
                    for (int k = 0; k < spec.colspan; ++k) {
                        occupiedUntil[col + k] = qMax(occupiedUntil.value(col + k, 0),
                                                      r + spec.rowspan);
                    }
                }
                col += spec.colspan;
            }
            for (auto it = occupiedUntil.constBegin(); it != occupiedUntil.constEnd(); ++it) {
                if (it.value() > r && it.key() >= cells.size()) {
                    ensureSize(it.key() + 1);
                }
            }
            maxCols = qMax(maxCols, cells.size());
            grid.append(cells);
        }
        if (maxCols <= 0) {
            return caption;
        }
        for (QVector<QString>& row : grid) {
            while (row.size() < maxCols) {
                row.append(QString());
            }
        }

        QVector<QString> headerCells;
        QVector<int> bodyRowIdx;
        if (headerIdx >= 0) {
            headerCells = grid.at(headerIdx);
            for (int r = 0; r < grid.size(); ++r) {
                if (r != headerIdx) {
                    bodyRowIdx.append(r);
                }
            }
        } else {
            for (int c = 0; c < maxCols; ++c) {
                headerCells.append(QString());
            }
            for (int r = 0; r < grid.size(); ++r) {
                bodyRowIdx.append(r);
            }
        }

        bool anyContent = false;
        for (const QString& cell : headerCells) {
            if (!cell.trimmed().isEmpty()) {
                anyContent = true;
                break;
            }
        }
        if (!anyContent) {
            for (const int r : bodyRowIdx) {
                for (const QString& cell : grid.at(r)) {
                    if (!cell.trimmed().isEmpty()) {
                        anyContent = true;
                        break;
                    }
                }
                if (anyContent) {
                    break;
                }
            }
        }
        if (!anyContent) {
            return caption;
        }

        auto formatRow = [](const QVector<QString>& cells) -> QString {
            QStringList cols;
            for (const QString& cell : cells) {
                cols.append(cell);
            }
            return QStringLiteral("| ") + cols.join(QStringLiteral(" | ")) + QStringLiteral(" |");
        };
        QStringList separatorCols;
        for (int c = 0; c < maxCols; ++c) {
            separatorCols.append(QStringLiteral("---"));
        }
        QStringList lines;
        lines.append(formatRow(headerCells));
        lines.append(QStringLiteral("| ") + separatorCols.join(QStringLiteral(" | "))
                     + QStringLiteral(" |"));
        for (const int r : bodyRowIdx) {
            lines.append(formatRow(grid.at(r)));
        }
        QString tableMd = lines.join(QLatin1Char('\n'));
        if (!caption.isEmpty()) {
            tableMd = caption + QStringLiteral("\n\n") + tableMd;
        }
        return tableMd;
    }

    QString finalizeCellInline(const QString& raw) const
    {
        QString s = raw.trimmed();
        while (s.startsWith(QLatin1String("<br>"))) {
            s.remove(0, 4);
        }
        while (s.endsWith(QLatin1String("<br>"))) {
            s.chop(4);
        }
        return s.trimmed();
    }

    void collectCellPieces(int parentIdx, QStringList& pieces) const
    {
        QString inlineBuf;
        auto flush = [&]() {
            const QString piece = finalizeCellInline(inlineBuf);
            inlineBuf.clear();
            if (!piece.isEmpty()) {
                pieces.append(piece);
            }
        };
        const Node& parent = doc_.nodes[parentIdx];
        for (const int child : parent.children) {
            const Node& node = doc_.nodes[child];
            if (node.type == NodeType::Text) {
                const QString part = renderInlineNode(child, true);
                if (inlineBuf.isEmpty()) {
                    if (!part.trimmed().isEmpty()) {
                        appendInlinePart(inlineBuf, part);
                    }
                } else {
                    appendInlinePart(inlineBuf, part);
                }
                continue;
            }
            if (isSkipped(node)) {
                continue;
            }
            if (node.tag == QLatin1String("br")) {
                appendInlinePart(inlineBuf, QStringLiteral("<br>"));
                continue;
            }
            if (!isBlockTag(node.tag)) {
                appendInlinePart(inlineBuf, renderInlineNode(child, true));
                continue;
            }
            flush();
            if (node.tag == QLatin1String("p") || node.tag == QLatin1String("div")
                || node.tag == QLatin1String("section") || node.tag == QLatin1String("article")
                || node.tag == QLatin1String("center") || node.tag == QLatin1String("summary")
                || node.tag == QLatin1String("figure") || node.tag == QLatin1String("figcaption")
                || node.tag == QLatin1String("dt") || node.tag == QLatin1String("dd")
                || node.tag == QLatin1String("blockquote") || node.tag == QLatin1String("li")
                || node.tag == QLatin1String("details") || node.tag == QLatin1String("address")
                || node.tag == QLatin1String("header") || node.tag == QLatin1String("footer")
                || node.tag == QLatin1String("main") || node.tag == QLatin1String("aside")
                || node.tag == QLatin1String("nav") || node.tag == QLatin1String("form")
                || node.tag == QLatin1String("fieldset")) {
                collectCellPieces(child, pieces);
            } else if (node.tag == QLatin1String("ul") || node.tag == QLatin1String("ol")) {
                QStringList items;
                for (const int liIdx : node.children) {
                    const Node& li = doc_.nodes[liIdx];
                    if (li.type == NodeType::Element && li.tag == QLatin1String("li")) {
                        QStringList sub;
                        collectCellPieces(liIdx, sub);
                        QString item;
                        for (QString s : sub) {
                            s = s.trimmed();
                            if (!s.isEmpty()) {
                                if (!item.isEmpty()) {
                                    item += QStringLiteral("<br>");
                                }
                                item += s;
                            }
                        }
                        if (!item.isEmpty()) {
                            items.append(item);
                        }
                    } else if (li.type == NodeType::Text && !isBlankText(li.text)) {
                        const QString s = renderInlineNode(liIdx, true).trimmed();
                        if (!s.isEmpty()) {
                            items.append(s);
                        }
                    }
                }
                if (!items.isEmpty()) {
                    pieces.append(items.join(QStringLiteral("<br>")));
                }
            } else if (node.tag == QLatin1String("pre")) {
                QString code = normalizeNewlines(extractPreText(child));
                if (code.startsWith(QLatin1Char('\n'))) {
                    code.remove(0, 1);
                }
                code.replace(QChar(0x00A0), QLatin1Char(' '));
                if (options_.escapeMarkdown) {
                    code = escapeMarkdownText(code);
                }
                code.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
                if (!code.trimmed().isEmpty()) {
                    pieces.append(code);
                }
            } else if (isHeadingTag(node.tag)) {
                const QString h = finalizeCellInline(renderInlineChildren(child, true));
                if (!h.isEmpty()) {
                    pieces.append(h);
                }
            } else if (node.tag == QLatin1String("table")) {
                const QString flat = flattenTableText(child);
                if (!flat.trimmed().isEmpty()) {
                    pieces.append(flat);
                }
            } else if (node.tag == QLatin1String("hr")) {
                // 单元格内水平线忽略
            } else if (node.tag == QLatin1String("tr") || node.tag == QLatin1String("td")
                       || node.tag == QLatin1String("th") || node.tag == QLatin1String("thead")
                       || node.tag == QLatin1String("tbody") || node.tag == QLatin1String("tfoot")) {
                collectCellPieces(child, pieces);
            } else {
                collectCellPieces(child, pieces);
            }
        }
        flush();
    }

    QString renderTableCell(int idx) const
    {
        QStringList pieces;
        collectCellPieces(idx, pieces);
        QStringList cleaned;
        for (QString piece : pieces) {
            piece = piece.trimmed();
            while (piece.startsWith(QLatin1String("<br>"))) {
                piece.remove(0, 4);
            }
            while (piece.endsWith(QLatin1String("<br>"))) {
                piece.chop(4);
            }
            piece = piece.trimmed();
            if (!piece.isEmpty()) {
                cleaned.append(piece);
            }
        }
        QString out = cleaned.join(QStringLiteral("<br>"));
        while (out.contains(QLatin1String(" <br>"))) {
            out.replace(QStringLiteral(" <br>"), QStringLiteral("<br>"));
        }
        while (out.contains(QLatin1String("<br> "))) {
            out.replace(QStringLiteral("<br> "), QStringLiteral("<br>"));
        }
        while (out.contains(QLatin1String("<br><br>"))) {
            out.replace(QStringLiteral("<br><br>"), QStringLiteral("<br>"));
        }
        return escapeTablePipes(out.trimmed());
    }

    QString renderBlockElement(int idx) const
    {
        const Node& node = doc_.nodes[idx];
        if (isSkipped(node)) {
            return QString();
        }
        const QString& tag = node.tag;
        if (tag == QLatin1String("hr")) {
            return QStringLiteral("---");
        }
        if (isHeadingTag(tag)) {
            const int level = tag.at(1).digitValue();
            QString content = finalizeParagraph(renderInlineChildren(idx, false));
            content.replace(QStringLiteral("  \n"), QStringLiteral(" "));
            content.replace(QLatin1Char('\n'), QLatin1Char(' '));
            content = content.simplified();
            if (content.isEmpty()) {
                return QString();
            }
            return QString(level, QLatin1Char('#')) + QLatin1Char(' ') + content;
        }
        if (tag == QLatin1String("p") || tag == QLatin1String("summary")
            || tag == QLatin1String("dt") || tag == QLatin1String("figcaption")
            || tag == QLatin1String("caption") || tag == QLatin1String("li")) {
            const QString text = applyInlineStyleEmphasis(node.attrs,
                                                          renderInlineChildren(idx, false));
            return finalizeParagraph(text);
        }
        if (tag == QLatin1String("pre")) {
            return renderCodeBlock(idx);
        }
        if (tag == QLatin1String("blockquote")) {
            const QString inner = renderBlocksForChildren(idx);
            if (inner.isEmpty()) {
                return QString();
            }
            QStringList lines = inner.split(QLatin1Char('\n'));
            for (QString& line : lines) {
                line = line.isEmpty() ? QStringLiteral(">") : QStringLiteral("> ") + line;
            }
            return lines.join(QLatin1Char('\n'));
        }
        if (tag == QLatin1String("ul") || tag == QLatin1String("ol")) {
            return renderList(idx);
        }
        if (tag == QLatin1String("table")) {
            return renderTable(idx);
        }
        if (tag == QLatin1String("td") || tag == QLatin1String("th")
            || tag == QLatin1String("tr") || tag == QLatin1String("thead")
            || tag == QLatin1String("tbody") || tag == QLatin1String("tfoot")) {
            return renderBlocksForChildren(idx);
        }
        if (tag == QLatin1String("br")) {
            return QString();
        }
        return renderBlocksForChildren(idx);
    }

    QString renderBlocksForChildren(int idx) const
    {
        return collectBlocks(idx).join(QStringLiteral("\n\n"));
    }

    QStringList collectBlocks(int parentIdx) const
    {
        QStringList blocks;
        QString inlineBuf;
        auto flushInline = [&]() {
            if (inlineBuf.isEmpty()) {
                return;
            }
            const QString para = finalizeParagraph(inlineBuf);
            inlineBuf.clear();
            if (!para.isEmpty()) {
                blocks.append(para);
            }
        };
        const Node& parent = doc_.nodes[parentIdx];
        const std::vector<int>& kids = parent.children;
        for (int k = 0; k < static_cast<int>(kids.size()); ++k) {
            const int child = kids.at(static_cast<size_t>(k));
            const Node& node = doc_.nodes[child];
            if (node.type == NodeType::Text) {
                const QString part = renderInlineNode(child, false);
                if (inlineBuf.isEmpty()) {
                    if (!part.trimmed().isEmpty()) {
                        appendInlinePart(inlineBuf, part);
                    }
                } else {
                    appendInlinePart(inlineBuf, part);
                }
                continue;
            }
            if (isSkipped(node)) {
                continue;
            }
            if (node.tag == QLatin1String("p") && isWordListParagraph(node)) {
                flushInline();
                QStringList lines;
                int j = k;
                while (j < static_cast<int>(kids.size())) {
                    const int c2 = kids.at(static_cast<size_t>(j));
                    const Node& n2 = doc_.nodes[c2];
                    if (n2.type == NodeType::Text) {
                        if (isBlankText(n2.text)) {
                            ++j;
                            continue;
                        }
                        break;
                    }
                    if (isSkipped(n2)) {
                        ++j;
                        continue;
                    }
                    if (n2.type == NodeType::Element && n2.tag == QLatin1String("p")
                        && isWordListParagraph(n2)) {
                        const QString line = renderWordListParagraph(c2);
                        if (!line.isEmpty()) {
                            lines.append(line);
                        }
                        ++j;
                        continue;
                    }
                    break;
                }
                if (!lines.isEmpty()) {
                    blocks.append(lines.join(QLatin1Char('\n')));
                }
                k = j - 1;
                continue;
            }
            if (isBlockTag(node.tag)) {
                flushInline();
                const QString block = renderBlockElement(child);
                if (!block.trimmed().isEmpty()) {
                    blocks.append(block);
                }
            } else {
                appendInlinePart(inlineBuf, renderInlineNode(child, false));
            }
        }
        flushInline();
        return blocks;
    }
};

QString normalizeFallback(QString text)
{
    text = normalizeNewlines(text);
    int start = 0;
    int end = text.size();
    while (start < end && text.at(start) == QLatin1Char('\n')) {
        ++start;
    }
    while (end > start && text.at(end - 1) == QLatin1Char('\n')) {
        --end;
    }
    return text.mid(start, end - start);
}

QString normalizeMarkdownOutput(QString md)
{
    md = normalizeNewlines(md);
    int start = 0;
    int end = md.size();
    while (start < end && (md.at(start) == QLatin1Char('\n') || md.at(start) == QLatin1Char(' '))) {
        if (md.at(start) == QLatin1Char(' ')) {
            break;
        }
        ++start;
    }
    while (end > start && md.at(end - 1) == QLatin1Char('\n')) {
        --end;
    }
    return md.mid(start, end - start);
}

} // namespace

QString htmlToMarkdown(const QString& html,
                       const QString& plainFallback,
                       const HtmlToMarkdownOptions& options)
{
    const QString normalizedHtml = normalizeNewlines(html);
    QString markdown;
    if (!normalizedHtml.trimmed().isEmpty()) {
        HtmlDocument doc;
        parseHtml(normalizedHtml, doc);
        MarkdownRenderer renderer(doc, options);
        markdown = normalizeMarkdownOutput(renderer.renderRoot());
    }
    if (markdown.trimmed().isEmpty()) {
        const QString fb = normalizeFallback(plainFallback);
        return fb.trimmed().isEmpty() ? QString() : fb;
    }
    return markdown;
}

QString htmlToMarkdown(const QString& html, const HtmlToMarkdownOptions& options)
{
    return htmlToMarkdown(html, QString(), options);
}

} // namespace qingmo
