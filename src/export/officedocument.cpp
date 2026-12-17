// QingMo - Office 文档生成实现（DOCX / EPUB 3）
#include "export/officedocument.h"

#include "core/markdownrenderer.h"
#include "themehtml.h"

#include <QBuffer>
#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace qingmo {
namespace office {
namespace {

/** 内嵌图片大小上限：20MB（与 HTML/PDF 导出一致）。 */
constexpr qint64 kMaxImageBytes = 20 * 1024 * 1024;

/** 固定 DOS 时间（2000-01-01 00:00:00），保证 ZIP 输出确定性。 */
constexpr quint16 kDosTime = 0x0000;
constexpr quint16 kDosDate = 0x2821;

/** 固定 OOXML / EPUB 元数据时间，保证相同输入输出完全一致。 */
constexpr const char* kFixedIsoTime = "2000-01-01T00:00:00Z";

/** XML 命名空间常量。 */
constexpr const char* kWordNs = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
constexpr const char* kRelNs = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr const char* kPackageRelNs = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr const char* kDrawingNs = "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
constexpr const char* kDrawingMainNs = "http://schemas.openxmlformats.org/drawingml/2006/main";
constexpr const char* kPictureNs = "http://schemas.openxmlformats.org/drawingml/2006/picture";
constexpr const char* kContentTypesNs = "http://schemas.openxmlformats.org/package/2006/content-types";
constexpr const char* kOfficeRelBase = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";

void setError(QString* error, const QString& message)
{
    if (error != nullptr) {
        *error = message;
    }
}

void clearError(QString* error)
{
    if (error != nullptr) {
        error->clear();
    }
}

// ---- XML / HTML 文本与实体工具 ----

/** 追加一个 Unicode 码点到 QString（处理代理对，非法码点转为替换字符）。 */
void appendCodePoint(QString& out, uint cp)
{
    if (cp <= 0xFFFF) {
        if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        out.append(QChar(static_cast<ushort>(cp)));
    } else if (cp <= 0x10FFFF) {
        cp -= 0x10000;
        out.append(QChar(static_cast<ushort>(0xD800 + (cp >> 10))));
        out.append(QChar(static_cast<ushort>(0xDC00 + (cp & 0x3FF))));
    } else {
        out.append(QChar(0xFFFD));
    }
}

const QHash<QString, uint>& namedHtmlEntities()
{
    static const QHash<QString, uint> map = {
        {QStringLiteral("amp"), 38},      {QStringLiteral("lt"), 60},
        {QStringLiteral("gt"), 62},       {QStringLiteral("quot"), 34},
        {QStringLiteral("apos"), 39},     {QStringLiteral("nbsp"), 160},
        {QStringLiteral("iexcl"), 161},   {QStringLiteral("cent"), 162},
        {QStringLiteral("pound"), 163},   {QStringLiteral("curren"), 164},
        {QStringLiteral("yen"), 165},     {QStringLiteral("brvbar"), 166},
        {QStringLiteral("sect"), 167},    {QStringLiteral("uml"), 168},
        {QStringLiteral("copy"), 169},    {QStringLiteral("ordf"), 170},
        {QStringLiteral("laquo"), 171},   {QStringLiteral("not"), 172},
        {QStringLiteral("shy"), 173},     {QStringLiteral("reg"), 174},
        {QStringLiteral("macr"), 175},    {QStringLiteral("deg"), 176},
        {QStringLiteral("plusmn"), 177},  {QStringLiteral("sup2"), 178},
        {QStringLiteral("sup3"), 179},    {QStringLiteral("acute"), 180},
        {QStringLiteral("micro"), 181},   {QStringLiteral("para"), 182},
        {QStringLiteral("middot"), 183},  {QStringLiteral("cedil"), 184},
        {QStringLiteral("sup1"), 185},    {QStringLiteral("ordm"), 186},
        {QStringLiteral("raquo"), 187},   {QStringLiteral("frac14"), 188},
        {QStringLiteral("frac12"), 189},  {QStringLiteral("frac34"), 190},
        {QStringLiteral("iquest"), 191},  {QStringLiteral("times"), 215},
        {QStringLiteral("divide"), 247},  {QStringLiteral("ndash"), 8211},
        {QStringLiteral("mdash"), 8212},  {QStringLiteral("lsquo"), 8216},
        {QStringLiteral("rsquo"), 8217},  {QStringLiteral("ldquo"), 8220},
        {QStringLiteral("rdquo"), 8221},  {QStringLiteral("bull"), 8226},
        {QStringLiteral("hellip"), 8230}, {QStringLiteral("permil"), 8240},
        {QStringLiteral("dagger"), 8224}, {QStringLiteral("Dagger"), 8225},
        {QStringLiteral("larr"), 8592},   {QStringLiteral("uarr"), 8593},
        {QStringLiteral("rarr"), 8594},   {QStringLiteral("darr"), 8595},
        {QStringLiteral("harr"), 8596},   {QStringLiteral("lArr"), 8656},
        {QStringLiteral("rArr"), 8658},   {QStringLiteral("hArr"), 8660},
        {QStringLiteral("le"), 8804},     {QStringLiteral("ge"), 8805},
        {QStringLiteral("ne"), 8800},     {QStringLiteral("asymp"), 8776},
        {QStringLiteral("equiv"), 8801},  {QStringLiteral("infin"), 8734},
        {QStringLiteral("sum"), 8721},    {QStringLiteral("prod"), 8719},
        {QStringLiteral("radic"), 8730},  {QStringLiteral("minus"), 8722},
        {QStringLiteral("lowast"), 8727}, {QStringLiteral("sdot"), 8901},
        {QStringLiteral("check"), 10003}, {QStringLiteral("cross"), 10007},
        {QStringLiteral("trade"), 8482},  {QStringLiteral("euro"), 8364},
        {QStringLiteral("ensp"), 8194},   {QStringLiteral("emsp"), 8195},
        {QStringLiteral("thinsp"), 8201},{QStringLiteral("zwnj"), 8204},
        {QStringLiteral("zwj"), 8205},    {QStringLiteral("lrm"), 8206},
        {QStringLiteral("rlm"), 8207},
    };
    return map;
}

/** 解码 HTML 实体（命名实体与十进制/十六进制数字实体）。未知实体保持原样。 */
QString decodeHtmlEntities(const QString& text)
{
    if (!text.contains(QLatin1Char('&'))) {
        return text;
    }
    QString out;
    out.reserve(text.size());
    const int n = text.size();
    int i = 0;
    while (i < n) {
        const QChar ch = text.at(i);
        if (ch != QLatin1Char('&')) {
            out += ch;
            ++i;
            continue;
        }
        const int semi = text.indexOf(QLatin1Char(';'), i + 1);
        if (semi < 0 || semi - i > 34) {
            out += ch;
            ++i;
            continue;
        }
        const QString entity = text.mid(i + 1, semi - i - 1);
        if (entity.isEmpty()) {
            out += ch;
            ++i;
            continue;
        }
        if (entity.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            uint cp = 0;
            if (entity.size() >= 2 && (entity.at(1) == QLatin1Char('x') || entity.at(1) == QLatin1Char('X'))) {
                cp = entity.mid(2).toUInt(&ok, 16);
            } else {
                cp = entity.mid(1).toUInt(&ok, 10);
            }
            if (ok) {
                appendCodePoint(out, cp == 0 ? 0xFFFD : cp);
                i = semi + 1;
                continue;
            }
        } else {
            const auto it = namedHtmlEntities().constFind(entity);
            if (it != namedHtmlEntities().constEnd()) {
                appendCodePoint(out, it.value());
                i = semi + 1;
                continue;
            }
        }
        out += ch;
        ++i;
    }
    return out;
}

/** XML 1.0 文本/属性转义：过滤非法控制字符、孤立代理项，并转义 & < > " '。 */
QString xmlEscape(const QString& text)
{
    QString out;
    out.reserve(text.size() + 16);
    const int n = text.size();
    int i = 0;
    while (i < n) {
        uint cp = text.at(i).unicode();
        int step = 1;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (i + 1 < n) {
                const uint low = text.at(i + 1).unicode();
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    step = 2;
                } else {
                    ++i;
                    continue;
                }
            } else {
                ++i;
                continue;
            }
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            ++i;
            continue;
        }

        const bool valid = (cp == 0x9 || cp == 0xA || cp == 0xD)
                           || (cp >= 0x20 && cp <= 0xD7FF)
                           || (cp >= 0xE000 && cp <= 0xFFFD)
                           || (cp >= 0x10000 && cp <= 0x10FFFF);
        if (valid) {
            switch (cp) {
            case '&':
                out += QStringLiteral("&amp;");
                break;
            case '<':
                out += QStringLiteral("&lt;");
                break;
            case '>':
                out += QStringLiteral("&gt;");
                break;
            case '"':
                out += QStringLiteral("&quot;");
                break;
            case '\'':
                out += QStringLiteral("&apos;");
                break;
            default:
                if (step == 2) {
                    out += text.at(i);
                    out += text.at(i + 1);
                } else {
                    out += text.at(i);
                }
                break;
            }
        }
        i += step;
    }
    return out;
}

// ---- ZIP 容器（Store 方法 0 + 自实现 CRC32）----

void appendLe16(QByteArray& out, quint16 value)
{
    out.append(static_cast<char>(value & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
}

void appendLe32(QByteArray& out, quint32 value)
{
    out.append(static_cast<char>(value & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
    out.append(static_cast<char>((value >> 16) & 0xFF));
    out.append(static_cast<char>((value >> 24) & 0xFF));
}

const quint32* crc32Table()
{
    static const QVector<quint32> table = [] {
        QVector<quint32> t(256);
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[static_cast<int>(i)] = c;
        }
        return t;
    }();
    return table.constData();
}

quint32 crc32Of(const QByteArray& data)
{
    const quint32* table = crc32Table();
    quint32 crc = 0xFFFFFFFFu;
    for (const char ch : data) {
        crc = table[(crc ^ static_cast<unsigned char>(ch)) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

/** 极简 ZIP 写入器：仅支持 Store 方法，UTF-8 文件名，无额外字段。 */
class ZipArchive
{
public:
    /** 添加一个文件条目；条目顺序即写入顺序（EPUB mimetype 需首先添加）。 */
    bool add(const QString& name, const QByteArray& data)
    {
        if (entries_.size() >= 65535 || data.size() > 0x7FFFFFFF) {
            return false;
        }
        ZipEntry entry;
        entry.name = name.toUtf8();
        if (entry.name.isEmpty() || entry.name.size() > 0xFFFF) {
            return false;
        }
        entry.data = data;
        entry.crc = crc32Of(data);
        for (const char ch : entry.name) {
            if (static_cast<unsigned char>(ch) >= 0x80) {
                entry.flags = 0x0800; // UTF-8 文件名
                break;
            }
        }
        entries_.append(entry);
        return true;
    }

    /** 组装完整 ZIP 字节流（local headers + central directory + EOCD）。 */
    QByteArray build() const
    {
        QByteArray out;
        QByteArray central;
        for (const ZipEntry& entry : entries_) {
            const quint32 offset = static_cast<quint32>(out.size());
            const quint32 size = static_cast<quint32>(entry.data.size());
            // Local file header
            appendLe32(out, 0x04034b50u);
            appendLe16(out, 20);
            appendLe16(out, entry.flags);
            appendLe16(out, 0);
            appendLe16(out, kDosTime);
            appendLe16(out, kDosDate);
            appendLe32(out, entry.crc);
            appendLe32(out, size);
            appendLe32(out, size);
            appendLe16(out, static_cast<quint16>(entry.name.size()));
            appendLe16(out, 0);
            out.append(entry.name);
            out.append(entry.data);

            // Central directory header
            appendLe32(central, 0x02014b50u);
            appendLe16(central, 20);
            appendLe16(central, 20);
            appendLe16(central, entry.flags);
            appendLe16(central, 0);
            appendLe16(central, kDosTime);
            appendLe16(central, kDosDate);
            appendLe32(central, entry.crc);
            appendLe32(central, size);
            appendLe32(central, size);
            appendLe16(central, static_cast<quint16>(entry.name.size()));
            appendLe16(central, 0);
            appendLe16(central, 0);
            appendLe16(central, 0);
            appendLe16(central, 0);
            appendLe32(central, 0);
            appendLe32(central, offset);
            central.append(entry.name);
        }
        const quint32 cdOffset = static_cast<quint32>(out.size());
        out.append(central);
        appendLe32(out, 0x06054b50u);
        appendLe16(out, 0);
        appendLe16(out, 0);
        appendLe16(out, static_cast<quint16>(entries_.size()));
        appendLe16(out, static_cast<quint16>(entries_.size()));
        appendLe32(out, static_cast<quint32>(central.size()));
        appendLe32(out, cdOffset);
        appendLe16(out, 0);
        return out;
    }

private:
    struct ZipEntry {
        QByteArray name;
        QByteArray data;
        quint32 crc = 0;
        quint16 flags = 0;
    };
    QVector<ZipEntry> entries_;
};

// ---- 轻量 HTML DOM 解析（md4c 输出 + 有限原始 HTML）----

struct HtmlNode {
    bool isText = false;
    QString tag;
    QHash<QString, QString> attrs;
    QString text;
    std::vector<std::unique_ptr<HtmlNode>> children;

    QString attr(const QString& name) const { return attrs.value(name); }
    bool hasAttr(const QString& name) const { return attrs.contains(name); }
};

using HtmlNodePtr = std::unique_ptr<HtmlNode>;

bool isVoidHtmlTag(const QString& tag)
{
    static const QSet<QString> tags = {
        QStringLiteral("area"),  QStringLiteral("base"), QStringLiteral("br"),
        QStringLiteral("col"),   QStringLiteral("embed"), QStringLiteral("hr"),
        QStringLiteral("img"),   QStringLiteral("input"), QStringLiteral("link"),
        QStringLiteral("meta"),  QStringLiteral("param"), QStringLiteral("source"),
        QStringLiteral("track"), QStringLiteral("wbr"),
    };
    return tags.contains(tag);
}

bool isBlockHtmlTag(const QString& tag)
{
    static const QSet<QString> tags = {
        QStringLiteral("address"), QStringLiteral("article"), QStringLiteral("aside"),
        QStringLiteral("blockquote"), QStringLiteral("dd"), QStringLiteral("details"),
        QStringLiteral("div"), QStringLiteral("dl"), QStringLiteral("dt"),
        QStringLiteral("fieldset"), QStringLiteral("figcaption"), QStringLiteral("figure"),
        QStringLiteral("footer"), QStringLiteral("form"), QStringLiteral("h1"),
        QStringLiteral("h2"), QStringLiteral("h3"), QStringLiteral("h4"),
        QStringLiteral("h5"), QStringLiteral("h6"), QStringLiteral("header"),
        QStringLiteral("hr"), QStringLiteral("li"), QStringLiteral("main"),
        QStringLiteral("nav"), QStringLiteral("ol"), QStringLiteral("p"),
        QStringLiteral("pre"), QStringLiteral("section"), QStringLiteral("table"),
        QStringLiteral("tbody"), QStringLiteral("td"), QStringLiteral("tfoot"),
        QStringLiteral("th"), QStringLiteral("thead"), QStringLiteral("tr"),
        QStringLiteral("ul"),
    };
    return tags.contains(tag);
}

class HtmlParser
{
public:
    HtmlNodePtr parse(const QString& html)
    {
        auto root = std::make_unique<HtmlNode>();
        root->tag = QStringLiteral("#root");
        std::vector<HtmlNode*> stack;
        stack.push_back(root.get());

        const int n = html.size();
        int pos = 0;
        while (pos < n) {
            const int lt = html.indexOf(QLatin1Char('<'), pos);
            if (lt < 0) {
                appendText(stack.back(), html.mid(pos));
                break;
            }
            if (lt > pos) {
                appendText(stack.back(), html.mid(pos, lt - pos));
            }
            pos = lt;

            if (html.mid(pos, 4) == QLatin1String("<!--")) {
                const int end = html.indexOf(QStringLiteral("-->"), pos + 4);
                pos = end < 0 ? n : end + 3;
                continue;
            }
            if (pos + 1 < n && (html.at(pos + 1) == QLatin1Char('!') || html.at(pos + 1) == QLatin1Char('?'))) {
                const int end = html.indexOf(QLatin1Char('>'), pos + 2);
                pos = end < 0 ? n : end + 1;
                continue;
            }
            if (pos + 1 < n && html.at(pos + 1) == QLatin1Char('/')) {
                const int gt = html.indexOf(QLatin1Char('>'), pos + 2);
                if (gt < 0) {
                    appendText(stack.back(), QStringLiteral("<"));
                    ++pos;
                    continue;
                }
                QString tag = html.mid(pos + 2, gt - (pos + 2)).trimmed();
                int sp = 0;
                while (sp < tag.size() && !tag.at(sp).isSpace()) {
                    ++sp;
                }
                tag = tag.left(sp).toLower();
                pos = gt + 1;
                if (!tag.isEmpty()) {
                    for (int k = static_cast<int>(stack.size()) - 1; k >= 1; --k) {
                        if (stack[static_cast<size_t>(k)]->tag == tag) {
                            stack.resize(static_cast<size_t>(k));
                            break;
                        }
                    }
                }
                continue;
            }
            if (pos + 1 >= n || !html.at(pos + 1).isLetter()) {
                appendText(stack.back(), QStringLiteral("<"));
                ++pos;
                continue;
            }

            // 查找标签结束 '>'，跳过引号内内容
            int i = pos + 1;
            bool inSingle = false;
            bool inDouble = false;
            int gt = -1;
            for (; i < n; ++i) {
                const QChar ch = html.at(i);
                if (inDouble) {
                    if (ch == QLatin1Char('"')) {
                        inDouble = false;
                    }
                } else if (inSingle) {
                    if (ch == QLatin1Char('\'')) {
                        inSingle = false;
                    }
                } else if (ch == QLatin1Char('"')) {
                    inDouble = true;
                } else if (ch == QLatin1Char('\'')) {
                    inSingle = true;
                } else if (ch == QLatin1Char('>')) {
                    gt = i;
                    break;
                }
            }
            if (gt < 0) {
                appendText(stack.back(), html.mid(pos));
                break;
            }

            QString inside = html.mid(pos + 1, gt - (pos + 1));
            pos = gt + 1;
            bool selfClosing = false;
            if (inside.endsWith(QLatin1Char('/'))) {
                selfClosing = true;
                inside.chop(1);
            }

            QString tag;
            QHash<QString, QString> attrs;
            parseTagInside(inside, &tag, &attrs);
            if (tag.isEmpty()) {
                appendText(stack.back(), QStringLiteral("<"));
                continue;
            }

            if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
                const QString closeTag = QStringLiteral("</") + tag;
                const int closePos = html.indexOf(closeTag, pos, Qt::CaseInsensitive);
                if (closePos < 0) {
                    pos = n;
                } else {
                    const int closeGt = html.indexOf(QLatin1Char('>'), closePos + closeTag.size());
                    pos = closeGt < 0 ? n : closeGt + 1;
                }
                continue;
            }

            auto node = std::make_unique<HtmlNode>();
            node->tag = tag;
            node->attrs = std::move(attrs);
            HtmlNode* raw = node.get();
            stack.back()->children.push_back(std::move(node));
            if (!selfClosing && !isVoidHtmlTag(tag) && stack.size() < 512) {
                stack.push_back(raw);
            }
        }
        return root;
    }

private:
    static void parseTagInside(const QString& inside, QString* tagOut, QHash<QString, QString>* attrs)
    {
        const int n = inside.size();
        int i = 0;
        auto skipSpace = [&]() {
            while (i < n && inside.at(i).isSpace()) {
                ++i;
            }
        };
        skipSpace();
        const int nameStart = i;
        while (i < n && !inside.at(i).isSpace() && inside.at(i) != QLatin1Char('/')
               && inside.at(i) != QLatin1Char('>')) {
            ++i;
        }
        *tagOut = inside.mid(nameStart, i - nameStart).toLower();
        while (i < n) {
            skipSpace();
            if (i >= n) {
                break;
            }
            if (inside.at(i) == QLatin1Char('/')) {
                ++i;
                continue;
            }
            const int attrStart = i;
            while (i < n && !inside.at(i).isSpace() && inside.at(i) != QLatin1Char('=')
                   && inside.at(i) != QLatin1Char('/') && inside.at(i) != QLatin1Char('>')) {
                ++i;
            }
            const QString name = inside.mid(attrStart, i - attrStart).toLower();
            if (name.isEmpty()) {
                ++i;
                continue;
            }
            skipSpace();
            QString value;
            if (i < n && inside.at(i) == QLatin1Char('=')) {
                ++i;
                skipSpace();
                if (i < n && (inside.at(i) == QLatin1Char('"') || inside.at(i) == QLatin1Char('\''))) {
                    const QChar quote = inside.at(i);
                    ++i;
                    const int valStart = i;
                    while (i < n && inside.at(i) != quote) {
                        ++i;
                    }
                    value = inside.mid(valStart, i - valStart);
                    if (i < n) {
                        ++i;
                    }
                } else {
                    const int valStart = i;
                    while (i < n && !inside.at(i).isSpace()) {
                        ++i;
                    }
                    value = inside.mid(valStart, i - valStart);
                }
            }
            attrs->insert(name, decodeHtmlEntities(value));
        }
    }

    static void appendText(HtmlNode* parent, const QString& raw)
    {
        if (raw.isEmpty()) {
            return;
        }
        const QString decoded = decodeHtmlEntities(raw);
        if (decoded.isEmpty()) {
            return;
        }
        if (!parent->children.empty() && parent->children.back()->isText) {
            parent->children.back()->text += decoded;
            return;
        }
        auto node = std::make_unique<HtmlNode>();
        node->isText = true;
        node->text = decoded;
        parent->children.push_back(std::move(node));
    }
};

/** 递归收集节点纯文本（<br> 记为换行，跳过 script/style）。 */
QString nodeText(const HtmlNode& node)
{
    if (node.isText) {
        return node.text;
    }
    if (node.tag == QLatin1String("script") || node.tag == QLatin1String("style")) {
        return QString();
    }
    if (node.tag == QLatin1String("br")) {
        return QStringLiteral("\n");
    }
    QString out;
    for (const HtmlNodePtr& child : node.children) {
        out += nodeText(*child);
    }
    return out;
}

/** 判断节点是否包含可见内容（非空白文本、图片、水平线、表格等）。 */
bool hasVisibleContent(const HtmlNode& node)
{
    if (node.isText) {
        return !node.text.trimmed().isEmpty();
    }
    if (node.tag == QLatin1String("script") || node.tag == QLatin1String("style")) {
        return false;
    }
    if (node.tag == QLatin1String("img") || node.tag == QLatin1String("hr")
        || node.tag == QLatin1String("table") || node.tag == QLatin1String("pre")) {
        return true;
    }
    for (const HtmlNodePtr& child : node.children) {
        if (hasVisibleContent(*child)) {
            return true;
        }
    }
    return false;
}

/** 判断一组节点中是否存在可见内联内容。 */
bool hasVisibleInline(const std::vector<const HtmlNode*>& nodes)
{
    for (const HtmlNode* node : nodes) {
        if (node == nullptr) {
            continue;
        }
        if (node->isText) {
            if (!node->text.trimmed().isEmpty()) {
                return true;
            }
            continue;
        }
        if (node->tag == QLatin1String("script") || node->tag == QLatin1String("style")) {
            continue;
        }
        if (node->tag == QLatin1String("img") || node->tag == QLatin1String("br")
            || !node->attr(QStringLiteral("class")).trimmed().isEmpty()) {
            return true;
        }
        if (hasVisibleContent(*node)) {
            return true;
        }
    }
    return false;
}

void collectChildPointers(const HtmlNode& node, std::vector<const HtmlNode*>* out)
{
    out->reserve(out->size() + node.children.size());
    for (const HtmlNodePtr& child : node.children) {
        out->push_back(child.get());
    }
}

// ---- 图片解析（沿用 exporter.cpp 的本地图片安全规则）----

QString imageMimeTypeForPath(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("png")) {
        return QStringLiteral("image/png");
    }
    if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")) {
        return QStringLiteral("image/jpeg");
    }
    if (suffix == QLatin1String("gif")) {
        return QStringLiteral("image/gif");
    }
    if (suffix == QLatin1String("bmp")) {
        return QStringLiteral("image/bmp");
    }
    if (suffix == QLatin1String("webp")) {
        return QStringLiteral("image/webp");
    }
    return QString();
}

QString localBaseDirectory(const QUrl& baseUrl)
{
    if (!baseUrl.isLocalFile()) {
        return QString();
    }
    const QString dirPath = baseUrl.toLocalFile();
    if (dirPath.isEmpty()) {
        return QString();
    }
    const QFileInfo info(dirPath);
    if (!info.exists() || !info.isDir()) {
        return QString();
    }
    return info.canonicalFilePath();
}

bool isInsideDirectory(const QString& canonicalBase, const QString& canonicalPath)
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

QString normalizedImageMime(const QString& raw)
{
    QString mime = raw.trimmed().toLower();
    if (mime == QLatin1String("image/jpg")) {
        mime = QStringLiteral("image/jpeg");
    }
    if (mime == QLatin1String("image/png") || mime == QLatin1String("image/jpeg")
        || mime == QLatin1String("image/gif") || mime == QLatin1String("image/bmp")
        || mime == QLatin1String("image/webp")) {
        return mime;
    }
    return QString();
}

QString extForImageMime(const QString& mime)
{
    if (mime == QLatin1String("image/png")) {
        return QStringLiteral("png");
    }
    if (mime == QLatin1String("image/jpeg")) {
        return QStringLiteral("jpeg");
    }
    if (mime == QLatin1String("image/gif")) {
        return QStringLiteral("gif");
    }
    if (mime == QLatin1String("image/bmp")) {
        return QStringLiteral("bmp");
    }
    if (mime == QLatin1String("image/webp")) {
        return QStringLiteral("webp");
    }
    return QString();
}

enum class ImageLoadStatus { Ok, Skipped, Remote, Error };

enum class ImageTarget { Docx, Epub };

struct ImageData {
    QByteArray bytes;
    QString mime;
    QString ext;
    int width = 0;
    int height = 0;
    double dpiX = 96.0;
    double dpiY = 96.0;
};

struct ImageLoadResult {
    ImageLoadStatus status = ImageLoadStatus::Skipped;
    ImageData image;
    QString remoteSrc;
    QString error;
};

/** 校验栅格数据并按目标格式必要时转换为 PNG，同时读取像素尺寸与 DPI。 */
void prepareImageData(const QByteArray& rawBytes, const QString& mimeRaw, ImageTarget target,
                      const QString& displayName, ImageLoadResult* result)
{
    const QString mime = normalizedImageMime(mimeRaw);
    if (mime.isEmpty()) {
        result->status = ImageLoadStatus::Skipped;
        return;
    }
    QImage image = QImage::fromData(rawBytes);
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        result->status = ImageLoadStatus::Skipped;
        return;
    }
    double dpiX = image.dotsPerMeterX() > 0 ? image.dotsPerMeterX() * 0.0254 : 96.0;
    double dpiY = image.dotsPerMeterY() > 0 ? image.dotsPerMeterY() * 0.0254 : 96.0;
    if (dpiX <= 0.0) {
        dpiX = 96.0;
    }
    if (dpiY <= 0.0) {
        dpiY = 96.0;
    }

    // Word 对 WebP 支持不一致；EPUB 3 核心图片类型不含 BMP/WebP，统一转 PNG
    const bool needConvert = (target == ImageTarget::Docx)
                                 ? (mime == QLatin1String("image/webp"))
                                 : (mime == QLatin1String("image/bmp")
                                    || mime == QLatin1String("image/webp"));
    QByteArray finalBytes = rawBytes;
    QString finalMime = mime;
    if (needConvert) {
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly)) {
            result->status = ImageLoadStatus::Skipped;
            return;
        }
        if (!image.save(&buffer, "PNG") || png.isEmpty()) {
            result->status = ImageLoadStatus::Skipped;
            return;
        }
        buffer.close();
        finalBytes = png;
        finalMime = QStringLiteral("image/png");
    }

    result->status = ImageLoadStatus::Ok;
    result->image.bytes = finalBytes;
    result->image.mime = finalMime;
    result->image.ext = extForImageMime(finalMime);
    result->image.width = image.width();
    result->image.height = image.height();
    result->image.dpiX = dpiX;
    result->image.dpiY = dpiY;
    result->error.clear();
    Q_UNUSED(displayName);
}

/** 解析图片地址：支持本地相对路径与 data URI；远程返回 Remote；不安全的本地路径跳过。 */
ImageLoadResult resolveImage(const QString& rawSrc, const QString& baseDir, ImageTarget target)
{
    ImageLoadResult result;
    const QString src = rawSrc.trimmed();
    if (src.isEmpty()) {
        return result;
    }

    if (src.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
        const int comma = src.indexOf(QLatin1Char(','));
        if (comma < 0) {
            return result;
        }
        const QString meta = src.mid(5, comma - 5);
        const QString payload = src.mid(comma + 1);
        const QStringList parts = meta.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        const QString mime = normalizedImageMime(parts.isEmpty() ? QString() : parts.first());
        if (mime.isEmpty()) {
            return result;
        }
        bool isBase64 = false;
        for (int i = 1; i < parts.size(); ++i) {
            if (parts.at(i).trimmed().compare(QStringLiteral("base64"), Qt::CaseInsensitive) == 0) {
                isBase64 = true;
                break;
            }
        }
        QByteArray bytes;
        if (isBase64) {
            QByteArray encoded = payload.toLatin1();
            encoded.replace("\n", "");
            encoded.replace("\r", "");
            encoded.replace(" ", "");
            encoded.replace("\t", "");
            const qint64 maxEncoded = (kMaxImageBytes / 3 + 1) * 4 + 16;
            if (encoded.size() > maxEncoded) {
                result.status = ImageLoadStatus::Error;
                result.error = QStringLiteral("图片超过大小限制（20MB）：data URI");
                return result;
            }
            bytes = QByteArray::fromBase64(encoded);
        } else {
            bytes = QByteArray::fromPercentEncoding(payload.toUtf8());
        }
        if (bytes.size() > kMaxImageBytes) {
            result.status = ImageLoadStatus::Error;
            result.error = QStringLiteral("图片超过大小限制（20MB）：data URI");
            return result;
        }
        if (bytes.isEmpty()) {
            return result;
        }
        prepareImageData(bytes, mime, target, QStringLiteral("data URI"), &result);
        return result;
    }

    if (src.startsWith(QStringLiteral("//")) || src.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
        || src.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        result.status = ImageLoadStatus::Remote;
        result.remoteSrc = src;
        return result;
    }

    // 绝对路径、协议相对地址与带协议的非 data URL 不读取
    if (src.startsWith(QLatin1Char('/')) || src.startsWith(QLatin1Char('\\'))) {
        return result;
    }
    {
        const int colonIndex = src.indexOf(QLatin1Char(':'));
        const int slashIndex = src.indexOf(QLatin1Char('/'));
        if (colonIndex >= 0 && (slashIndex < 0 || colonIndex < slashIndex)) {
            return result;
        }
    }
    if (baseDir.isEmpty()) {
        return result;
    }

    const QString decoded = QUrl::fromPercentEncoding(src.toUtf8());
    if (decoded.isEmpty() || decoded.contains(QChar::Null)) {
        return result;
    }
    if (decoded.startsWith(QLatin1Char('/')) || decoded.startsWith(QLatin1Char('\\'))
        || decoded.startsWith(QStringLiteral("//")) || QDir::isAbsolutePath(decoded)) {
        return result;
    }

    const QString mime = imageMimeTypeForPath(decoded);
    if (mime.isEmpty()) {
        return result;
    }
    const QFileInfo info(QDir(baseDir).filePath(decoded));
    if (!info.exists() || !info.isFile()) {
        return result;
    }
    const QString canonicalPath = info.canonicalFilePath();
    if (!isInsideDirectory(baseDir, canonicalPath)) {
        return result;
    }
    if (info.size() < 0) {
        return result;
    }
    if (info.size() > kMaxImageBytes) {
        result.status = ImageLoadStatus::Error;
        result.error = QStringLiteral("图片超过大小限制（20MB）：%1").arg(decoded);
        return result;
    }

    QFile file(canonicalPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return result;
    }
    const QByteArray bytes = file.read(kMaxImageBytes + 1);
    file.close();
    if (bytes.size() > kMaxImageBytes) {
        result.status = ImageLoadStatus::Error;
        result.error = QStringLiteral("图片超过大小限制（20MB）：%1").arg(decoded);
        return result;
    }
    if (bytes.isEmpty()) {
        return result;
    }
    prepareImageData(bytes, mime, target, decoded, &result);
    return result;
}

// ---- DOCX（OOXML）生成 ----

constexpr qint64 kDocxMaxImageWidthEmu = 5486400;  // 6.0 英寸
constexpr qint64 kDocxMaxImageHeightEmu = 7772400; // 8.5 英寸

const char* kXmlDeclaration = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

struct DocxRel {
    QString id;
    QString typeUrl;
    QString target;
    bool external = false;
};

struct DocxMedia {
    ImageData image;
    QString mediaName;
    QString relId;
};

struct DocxNumDef {
    int numId = 0;
    int abstractId = 0;
    int level = 0;
    int start = 1;
};

struct InlineStyle {
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool underline = false;
    bool code = false;
    bool superscript = false;
    bool subscript = false;
    bool hyperlink = false;
};

struct BlockCtx {
    bool inQuote = false;
    int listLevel = 0;
};

bool isExternalHref(const QString& href)
{
    const QString h = href.trimmed();
    return h.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
           || h.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)
           || h.startsWith(QStringLiteral("mailto:"), Qt::CaseInsensitive)
           || h.startsWith(QStringLiteral("ftp://"), Qt::CaseInsensitive);
}

bool isTaskListItem(const HtmlNode& li)
{
    const QString cls = li.attr(QStringLiteral("class"));
    const QString style = li.attr(QStringLiteral("style")).toLower();
    if (cls.contains(QStringLiteral("task-list-item"), Qt::CaseInsensitive)
        || style.contains(QStringLiteral("list-style-type:none"))) {
        return true;
    }
    const QString text = nodeText(li).trimmed();
    return text.startsWith(QChar(0x2611)) || text.startsWith(QChar(0x2610));
}

QString docxCodeRunProps()
{
    return QStringLiteral(
        "<w:rFonts w:ascii=\"Consolas\" w:hAnsi=\"Consolas\" w:eastAsia=\"Microsoft YaHei\" "
        "w:cs=\"Consolas\"/><w:sz w:val=\"18\"/><w:szCs w:val=\"18\"/>");
}

QString docxStylesXml()
{
    QString s;
    s += QString::fromLatin1(kXmlDeclaration);
    s += QStringLiteral("<w:styles xmlns:w=\"%1\">\n").arg(QString::fromLatin1(kWordNs));
    s += QStringLiteral(
        "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\" "
        "w:eastAsia=\"Microsoft YaHei\" w:cs=\"Calibri\"/><w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/>"
        "<w:lang w:val=\"en-US\" w:eastAsia=\"zh-CN\"/></w:rPr></w:rPrDefault>"
        "<w:pPrDefault><w:pPr><w:spacing w:after=\"120\" w:line=\"276\" w:lineRule=\"auto\"/>"
        "</w:pPr></w:pPrDefault></w:docDefaults>\n");
    s += QStringLiteral(
        "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/>"
        "<w:qFormat/></w:style>\n");
    s += QStringLiteral(
        "<w:style w:type=\"character\" w:default=\"1\" w:styleId=\"DefaultParagraphFont\">"
        "<w:name w:val=\"Default Paragraph Font\"/><w:uiPriority w:val=\"1\"/><w:semiHidden/>"
        "<w:unhideWhenUsed/></w:style>\n");

    const int sizes[6] = {32, 28, 24, 22, 20, 18};
    const int before[6] = {280, 240, 200, 160, 140, 120};
    const int after[6] = {140, 120, 100, 80, 80, 80};
    for (int i = 1; i <= 6; ++i) {
        s += QStringLiteral(
                 "<w:style w:type=\"paragraph\" w:styleId=\"Heading%1\"><w:name w:val=\"heading %1\"/>"
                 "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"9\"/>"
                 "<w:qFormat/><w:pPr><w:keepNext/><w:keepLines/><w:spacing w:before=\"%2\" "
                 "w:after=\"%3\"/><w:outlineLvl w:val=\"%4\"/></w:pPr><w:rPr><w:b/><w:bCs/>"
                 "<w:color w:val=\"1F2328\"/><w:sz w:val=\"%5\"/><w:szCs w:val=\"%5\"/></w:rPr>"
                 "</w:style>\n")
                 .arg(i)
                 .arg(before[i - 1])
                 .arg(after[i - 1])
                 .arg(i - 1)
                 .arg(sizes[i - 1]);
    }
    s += QStringLiteral(
        "<w:style w:type=\"paragraph\" w:styleId=\"CodeBlock\"><w:name w:val=\"Code Block\"/>"
        "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/><w:pPr><w:keepLines/>"
        "<w:pBdr><w:top w:val=\"single\" w:sz=\"4\" w:space=\"4\" w:color=\"D0D7DE\"/>"
        "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"4\" w:color=\"D0D7DE\"/>"
        "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"4\" w:color=\"D0D7DE\"/>"
        "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"4\" w:color=\"D0D7DE\"/></w:pBdr>"
        "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"F6F8FA\"/>"
        "<w:spacing w:before=\"120\" w:after=\"120\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
        "<w:rPr><w:rFonts w:ascii=\"Consolas\" w:hAnsi=\"Consolas\" w:eastAsia=\"Microsoft YaHei\" "
        "w:cs=\"Consolas\"/><w:sz w:val=\"18\"/><w:szCs w:val=\"18\"/></w:rPr></w:style>\n");
    s += QStringLiteral(
        "<w:style w:type=\"paragraph\" w:styleId=\"Quote\"><w:name w:val=\"Quote\"/>"
        "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/><w:pPr>"
        "<w:pBdr><w:left w:val=\"single\" w:sz=\"12\" w:space=\"8\" w:color=\"D0D7DE\"/></w:pBdr>"
        "<w:spacing w:before=\"80\" w:after=\"120\"/><w:ind w:left=\"720\"/></w:pPr>"
        "<w:rPr><w:color w:val=\"57606A\"/></w:rPr></w:style>\n");
    s += QStringLiteral(
        "<w:style w:type=\"paragraph\" w:styleId=\"TableText\"><w:name w:val=\"Table Text\"/>"
        "<w:basedOn w:val=\"Normal\"/><w:qFormat/><w:pPr><w:spacing w:before=\"40\" w:after=\"40\" "
        "w:line=\"240\" w:lineRule=\"auto\"/></w:pPr></w:style>\n");
    s += QStringLiteral(
        "<w:style w:type=\"character\" w:styleId=\"Hyperlink\"><w:name w:val=\"Hyperlink\"/>"
        "<w:basedOn w:val=\"DefaultParagraphFont\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/>"
        "<w:rPr><w:color w:val=\"0563C1\"/><w:u w:val=\"single\"/></w:rPr></w:style>\n");
    s += QStringLiteral("</w:styles>\n");
    return s;
}

QString docxLevelsXml(bool decimal)
{
    QString levels;
    for (int lvl = 0; lvl < 9; ++lvl) {
        const int left = 720 * (lvl + 1);
        QString lvlText;
        if (decimal) {
            lvlText = QStringLiteral("%") + QString::number(lvl + 1) + QStringLiteral(".");
        } else {
            lvlText = QStringLiteral("•");
        }
        // 注意：lvlText 本身含 %1 等编号占位符，不能先插入再链式 .arg()，否则会被二次替换
        QString level;
        level += QStringLiteral("<w:lvl w:ilvl=\"%1\"><w:start w:val=\"1\"/><w:numFmt w:val=\"%2\"/>"
                                "<w:lvlText w:val=\"")
                     .arg(lvl)
                     .arg(decimal ? QStringLiteral("decimal") : QStringLiteral("bullet"));
        level += xmlEscape(lvlText);
        level += QStringLiteral("\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:tabs>"
                                "<w:tab w:val=\"num\" w:pos=\"%1\"/></w:tabs><w:ind w:left=\"%1\" "
                                "w:hanging=\"360\"/></w:pPr><w:rPr><w:rFonts w:ascii=\"%2\" "
                                "w:hAnsi=\"%2\" w:hint=\"default\"/></w:rPr></w:lvl>\n")
                     .arg(left)
                     .arg(decimal ? QStringLiteral("Calibri") : QStringLiteral("Arial"));
        levels += level;
    }
    return levels;
}

class DocxWriter
{
public:
    explicit DocxWriter(const ExportContext& ctx)
        : ctx_(ctx)
        , baseDir_(localBaseDirectory(ctx.baseUrl))
    {
        rels_.append({QStringLiteral("rId1"),
                      QString::fromLatin1(kOfficeRelBase) + QStringLiteral("styles"),
                      QStringLiteral("styles.xml"), false});
        rels_.append({QStringLiteral("rId2"),
                      QString::fromLatin1(kOfficeRelBase) + QStringLiteral("numbering"),
                      QStringLiteral("numbering.xml"), false});
        nextRelId_ = 3;
    }

    bool build(const QString& markdown, const QString& html, QByteArray* outBytes, QString* error)
    {
        if (markdown.trimmed().isEmpty()) {
            setError(error, QStringLiteral("Markdown 内容为空，无法导出 Word 文档"));
            return false;
        }
        HtmlParser parser;
        HtmlNodePtr root = parser.parse(html);
        std::vector<const HtmlNode*> top;
        collectChildPointers(*root, &top);
        renderFlow(top, BlockCtx{});
        if (failed_) {
            setError(error, error_.isEmpty() ? QStringLiteral("Word 文档生成失败") : error_);
            return false;
        }
        if (body_.trimmed().isEmpty()) {
            body_ = QStringLiteral("<w:p/>\n");
        }

        ZipArchive zip;
        bool ok = true;
        ok = ok && zip.add(QStringLiteral("[Content_Types].xml"), buildContentTypesXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("_rels/.rels"), buildRootRelsXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("word/document.xml"), buildDocumentXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("word/styles.xml"), docxStylesXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("word/numbering.xml"), buildNumberingXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("word/_rels/document.xml.rels"),
                           buildDocumentRelsXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("docProps/core.xml"), buildCoreXml().toUtf8());
        ok = ok && zip.add(QStringLiteral("docProps/app.xml"), buildAppXml().toUtf8());
        for (const DocxMedia& media : media_) {
            ok = ok && zip.add(QStringLiteral("word/media/") + media.mediaName, media.image.bytes);
        }
        if (!ok) {
            setError(error, QStringLiteral("Word 文档打包失败：条目数量或大小超出限制"));
            return false;
        }
        if (outBytes != nullptr) {
            *outBytes = zip.build();
        }
        return true;
    }

private:
    QString nextRelIdString() { return QStringLiteral("rId%1").arg(nextRelId_++); }

    QString allocateRel(const QString& typeSuffix, const QString& target, bool external)
    {
        const QString id = nextRelIdString();
        rels_.append({id, QString::fromLatin1(kOfficeRelBase) + typeSuffix, target, external});
        return id;
    }

    QString hyperlinkRelId(const QString& href)
    {
        const auto it = hyperlinkRels_.constFind(href);
        if (it != hyperlinkRels_.constEnd()) {
            return it.value();
        }
        const QString id = allocateRel(QStringLiteral("hyperlink"), href, true);
        hyperlinkRels_.insert(href, id);
        return id;
    }

    bool addMedia(const ImageData& data, QString* relIdOut)
    {
        const QByteArray hash = QCryptographicHash::hash(data.bytes, QCryptographicHash::Sha1).toHex();
        const QString key = QString::fromLatin1(hash) + QLatin1Char('|') + data.ext;
        const auto it = mediaByKey_.constFind(key);
        if (it != mediaByKey_.constEnd()) {
            if (relIdOut != nullptr) {
                *relIdOut = media_.at(it.value()).relId;
            }
            return true;
        }
        const QString mediaName = QStringLiteral("image%1.%2").arg(media_.size() + 1).arg(data.ext);
        const QString relId = allocateRel(QStringLiteral("image"),
                                          QStringLiteral("media/") + mediaName, false);
        media_.append({data, mediaName, relId});
        mediaByKey_.insert(key, media_.size() - 1);
        if (relIdOut != nullptr) {
            *relIdOut = relId;
        }
        return true;
    }

    int allocateNumbering(bool ordered, int level, int start)
    {
        const int id = nextNumId_++;
        nums_.append({id, ordered ? 1 : 0, level, start});
        return id;
    }

    QString runPropertiesXml(const InlineStyle& st) const
    {
        QString rPr;
        if (st.code) {
            rPr += QStringLiteral(
                "<w:rFonts w:ascii=\"Consolas\" w:hAnsi=\"Consolas\" w:eastAsia=\"Microsoft YaHei\" "
                "w:cs=\"Consolas\"/>");
        }
        if (st.bold) {
            rPr += QStringLiteral("<w:b/><w:bCs/>");
        }
        if (st.italic) {
            rPr += QStringLiteral("<w:i/><w:iCs/>");
        }
        if (st.strike) {
            rPr += QStringLiteral("<w:strike/>");
        }
        if (st.hyperlink) {
            rPr += QStringLiteral("<w:color w:val=\"0563C1\"/>");
        }
        if (st.code) {
            rPr += QStringLiteral("<w:sz w:val=\"19\"/><w:szCs w:val=\"19\"/>");
        }
        if (st.hyperlink || st.underline) {
            rPr += QStringLiteral("<w:u w:val=\"single\"/>");
        }
        if (st.code) {
            rPr += QStringLiteral("<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"F6F8FA\"/>");
        }
        if (st.superscript) {
            rPr += QStringLiteral("<w:vertAlign w:val=\"superscript\"/>");
        } else if (st.subscript) {
            rPr += QStringLiteral("<w:vertAlign w:val=\"subscript\"/>");
        }
        return rPr;
    }

    QString buildRun(const QString& text, const InlineStyle& st) const
    {
        QString run = QStringLiteral("<w:r>");
        const QString rPr = runPropertiesXml(st);
        if (!rPr.isEmpty()) {
            run += QStringLiteral("<w:rPr>") + rPr + QStringLiteral("</w:rPr>");
        }
        run += QStringLiteral("<w:t xml:space=\"preserve\">") + xmlEscape(text) + QStringLiteral("</w:t>");
        run += QStringLiteral("</w:r>");
        return run;
    }

    void emitTextRuns(const QString& text, const InlineStyle& st, QString* out) const
    {
        if (text.isEmpty()) {
            return;
        }
        QString normalized = text;
        normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        const QStringList parts = normalized.split(QLatin1Char('\n'));
        for (int i = 0; i < parts.size(); ++i) {
            if (i > 0) {
                *out += QStringLiteral("<w:r><w:br/></w:r>");
            }
            if (!parts.at(i).isEmpty()) {
                *out += buildRun(parts.at(i), st);
            }
        }
    }

    void renderImageNode(const HtmlNode& node, QString* out)
    {
        const QString src = node.attr(QStringLiteral("src"));
        const QString alt = node.attr(QStringLiteral("alt"));
        const ImageLoadResult res = resolveImage(src, baseDir_, ImageTarget::Docx);
        if (res.status == ImageLoadStatus::Error) {
            failed_ = true;
            error_ = res.error.isEmpty() ? QStringLiteral("图片解析失败") : res.error;
            return;
        }
        if (res.status != ImageLoadStatus::Ok) {
            const QString altText = alt.trimmed();
            if (!altText.isEmpty()) {
                InlineStyle fallback;
                fallback.italic = true;
                *out += buildRun(QStringLiteral("[图片：") + altText + QStringLiteral("]"), fallback);
            }
            return;
        }

        QString relId;
        if (!addMedia(res.image, &relId)) {
            failed_ = true;
            error_ = QStringLiteral("无法写入图片资源");
            return;
        }
        const int docPrId = nextDocPrId_++;
        double widthEmu = static_cast<double>(res.image.width) / res.image.dpiX * 914400.0;
        double heightEmu = static_cast<double>(res.image.height) / res.image.dpiY * 914400.0;
        // HTML img 指定逻辑像素尺寸时（如数学公式图片），按 96 DPI 换算为 EMU
        bool attrWOk = false;
        bool attrHOk = false;
        const int attrW = node.attr(QStringLiteral("width")).trimmed().toInt(&attrWOk);
        const int attrH = node.attr(QStringLiteral("height")).trimmed().toInt(&attrHOk);
        if (attrWOk && attrHOk && attrW > 0 && attrH > 0) {
            widthEmu = static_cast<double>(attrW) / 96.0 * 914400.0;
            heightEmu = static_cast<double>(attrH) / 96.0 * 914400.0;
        }
        double scale = 1.0;
        if (widthEmu > static_cast<double>(kDocxMaxImageWidthEmu)) {
            scale = std::min(scale, static_cast<double>(kDocxMaxImageWidthEmu) / widthEmu);
        }
        if (heightEmu > static_cast<double>(kDocxMaxImageHeightEmu)) {
            scale = std::min(scale, static_cast<double>(kDocxMaxImageHeightEmu) / heightEmu);
        }
        const qint64 cx = qMax<qint64>(1, static_cast<qint64>(std::llround(widthEmu * scale)));
        const qint64 cy = qMax<qint64>(1, static_cast<qint64>(std::llround(heightEmu * scale)));
        const QString pictureName = QStringLiteral("image%1.%2").arg(docPrId).arg(res.image.ext);

        QString drawing;
        drawing += QStringLiteral("<w:r><w:drawing>");
        drawing += QStringLiteral("<wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">");
        drawing += QStringLiteral("<wp:extent cx=\"%1\" cy=\"%2\"/>").arg(cx).arg(cy);
        drawing += QStringLiteral("<wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>");
        drawing += QStringLiteral("<wp:docPr id=\"%1\" name=\"Picture %1\" descr=\"%2\"/>")
                       .arg(docPrId)
                       .arg(xmlEscape(alt));
        drawing += QStringLiteral(
            "<wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>");
        drawing += QStringLiteral(
            "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">");
        drawing += QStringLiteral(
            "<pic:pic><pic:nvPicPr><pic:cNvPr id=\"%1\" name=\"%2\"/><pic:cNvPicPr/></pic:nvPicPr>")
                       .arg(docPrId)
                       .arg(xmlEscape(pictureName));
        drawing += QStringLiteral(
            "<pic:blipFill><a:blip r:embed=\"%1\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>")
                       .arg(relId);
        drawing += QStringLiteral(
            "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%1\" cy=\"%2\"/></a:xfrm>"
            "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>")
                       .arg(cx)
                       .arg(cy);
        drawing += QStringLiteral("</a:graphicData></a:graphic></wp:inline></w:drawing></w:r>");
        *out += drawing;
    }

    void renderInlineNode(const HtmlNode& node, const InlineStyle& st, QString* out)
    {
        if (failed_) {
            return;
        }
        if (node.isText) {
            emitTextRuns(node.text, st, out);
            return;
        }
        const QString& tag = node.tag;
        if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
            return;
        }
        if (tag == QLatin1String("br")) {
            *out += QStringLiteral("<w:r><w:br/></w:r>");
            return;
        }
        if (tag == QLatin1String("img")) {
            renderImageNode(node, out);
            return;
        }
        if (tag == QLatin1String("strong") || tag == QLatin1String("b")) {
            InlineStyle inner = st;
            inner.bold = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("em") || tag == QLatin1String("i")) {
            InlineStyle inner = st;
            inner.italic = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("s") || tag == QLatin1String("del") || tag == QLatin1String("strike")) {
            InlineStyle inner = st;
            inner.strike = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("u") || tag == QLatin1String("ins")) {
            InlineStyle inner = st;
            inner.underline = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("code")) {
            InlineStyle inner = st;
            inner.code = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("sup")) {
            InlineStyle inner = st;
            inner.superscript = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("sub")) {
            InlineStyle inner = st;
            inner.subscript = true;
            renderInlineChildren(node, inner, out);
            return;
        }
        if (tag == QLatin1String("a")) {
            const QString href = node.attr(QStringLiteral("href")).trimmed();
            if (isExternalHref(href)) {
                InlineStyle inner = st;
                inner.hyperlink = true;
                QString content;
                renderInlineChildren(node, inner, &content);
                if (!failed_ && !content.isEmpty()) {
                    *out += QStringLiteral("<w:hyperlink r:id=\"%1\" w:history=\"1\">")
                                .arg(hyperlinkRelId(href))
                            + content + QStringLiteral("</w:hyperlink>");
                }
            } else {
                renderInlineChildren(node, st, out);
            }
            return;
        }
        renderInlineChildren(node, st, out);
    }

    void renderInlineChildren(const HtmlNode& node, const InlineStyle& st, QString* out)
    {
        for (const HtmlNodePtr& child : node.children) {
            if (failed_) {
                return;
            }
            renderInlineNode(*child, st, out);
        }
    }

    void renderInlineList(const std::vector<const HtmlNode*>& nodes, const InlineStyle& st,
                          QString* out)
    {
        for (const HtmlNode* node : nodes) {
            if (failed_) {
                return;
            }
            if (node != nullptr) {
                renderInlineNode(*node, st, out);
            }
        }
    }

    QString makeParagraph(const QString& pPr, const QString& runs) const
    {
        QString p = QStringLiteral("<w:p>");
        if (!pPr.isEmpty()) {
            p += QStringLiteral("<w:pPr>") + pPr + QStringLiteral("</w:pPr>");
        }
        p += runs;
        p += QStringLiteral("</w:p>\n");
        return p;
    }

    QString renderBlocksToString(const std::vector<const HtmlNode*>& nodes, BlockCtx ctx)
    {
        const QString saved = body_;
        body_.clear();
        renderFlow(nodes, ctx);
        const QString result = body_;
        body_ = saved;
        return result;
    }

    void renderFlow(const std::vector<const HtmlNode*>& nodes, BlockCtx ctx)
    {
        std::vector<const HtmlNode*> pending;
        auto flush = [&]() {
            if (pending.empty()) {
                return;
            }
            if (hasVisibleInline(pending)) {
                QString runs;
                InlineStyle st;
                renderInlineList(pending, st, &runs);
                if (failed_) {
                    pending.clear();
                    return;
                }
                QString pPr;
                if (ctx.inQuote) {
                    pPr += QStringLiteral("<w:pStyle w:val=\"Quote\"/>");
                }
                if (ctx.listLevel > 0) {
                    pPr += QStringLiteral("<w:ind w:left=\"%1\"/>").arg(720 * ctx.listLevel);
                }
                body_ += makeParagraph(pPr, runs);
            }
            pending.clear();
        };

        for (const HtmlNode* node : nodes) {
            if (failed_ || node == nullptr) {
                break;
            }
            if (node->isText) {
                pending.push_back(node);
                continue;
            }
            const QString& tag = node->tag;
            if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
                continue;
            }
            if (isBlockHtmlTag(tag)) {
                flush();
                if (failed_) {
                    break;
                }
                renderBlockNode(*node, ctx);
            } else {
                pending.push_back(node);
            }
        }
        flush();
    }

    void renderBlockNode(const HtmlNode& node, BlockCtx ctx)
    {
        if (failed_) {
            return;
        }
        const QString& tag = node.tag;
        if (tag.size() == 2 && tag.at(0) == QLatin1Char('h') && tag.at(1) >= QLatin1Char('1')
            && tag.at(1) <= QLatin1Char('6')) {
            const int level = tag.at(1).unicode() - QLatin1Char('0').unicode();
            QString pPr = QStringLiteral("<w:pStyle w:val=\"Heading%1\"/>").arg(level);
            const QString align = node.attr(QStringLiteral("align")).toLower();
            if (align == QLatin1String("center") || align == QLatin1String("right")
                || align == QLatin1String("left")) {
                pPr += QStringLiteral("<w:jc w:val=\"%1\"/>").arg(align);
            }
            QString runs;
            InlineStyle st;
            renderInlineChildren(node, st, &runs);
            if (!failed_) {
                body_ += makeParagraph(pPr, runs);
            }
            return;
        }
        if (tag == QLatin1String("p")) {
            QString pPr;
            if (ctx.inQuote) {
                pPr += QStringLiteral("<w:pStyle w:val=\"Quote\"/>");
            }
            if (ctx.listLevel > 0) {
                pPr += QStringLiteral("<w:ind w:left=\"%1\"/>").arg(720 * ctx.listLevel);
            }
            const QString align = node.attr(QStringLiteral("align")).toLower();
            if (align == QLatin1String("center") || align == QLatin1String("right")
                || align == QLatin1String("left")) {
                pPr += QStringLiteral("<w:jc w:val=\"%1\"/>").arg(align);
            }
            QString runs;
            InlineStyle st;
            renderInlineChildren(node, st, &runs);
            if (!failed_) {
                body_ += makeParagraph(pPr, runs);
            }
            return;
        }
        if (tag == QLatin1String("blockquote")) {
            std::vector<const HtmlNode*> kids;
            collectChildPointers(node, &kids);
            BlockCtx inner = ctx;
            inner.inQuote = true;
            renderFlow(kids, inner);
            return;
        }
        if (tag == QLatin1String("ul") || tag == QLatin1String("ol")) {
            renderList(node, ctx.listLevel, ctx.inQuote);
            return;
        }
        if (tag == QLatin1String("pre")) {
            renderCodeBlock(node, ctx);
            return;
        }
        if (tag == QLatin1String("table")) {
            renderTable(node, ctx);
            return;
        }
        if (tag == QLatin1String("hr")) {
            body_ += QStringLiteral(
                "<w:p><w:pPr><w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" "
                "w:color=\"D0D7DE\"/></w:pBdr><w:spacing w:before=\"120\" w:after=\"120\"/>"
                "</w:pPr></w:p>\n");
            return;
        }
        if (isBlockHtmlTag(tag)) {
            std::vector<const HtmlNode*> kids;
            collectChildPointers(node, &kids);
            renderFlow(kids, ctx);
            return;
        }
        // 兜底：按内联内容输出段落
        QString runs;
        InlineStyle st;
        renderInlineNode(node, st, &runs);
        if (!failed_ && !runs.isEmpty()) {
            body_ += makeParagraph(QString(), runs);
        }
    }

    void renderCodeBlock(const HtmlNode& node, BlockCtx ctx)
    {
        QString text = nodeText(node);
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        if (text.endsWith(QLatin1Char('\n'))) {
            text.chop(1);
        }
        text.replace(QLatin1Char('\t'), QStringLiteral("    "));
        const QStringList lines = text.split(QLatin1Char('\n'), Qt::KeepEmptyParts);

        QString pPr = QStringLiteral("<w:pStyle w:val=\"CodeBlock\"/>");
        if (ctx.listLevel > 0) {
            pPr += QStringLiteral("<w:ind w:left=\"%1\"/>").arg(720 * ctx.listLevel);
        }
        QString runs;
        const QString codeProps = docxCodeRunProps();
        bool hasText = false;
        for (int i = 0; i < lines.size(); ++i) {
            if (i > 0) {
                runs += QStringLiteral("<w:r><w:br/></w:r>");
            }
            if (lines.at(i).isEmpty()) {
                continue;
            }
            hasText = true;
            runs += QStringLiteral("<w:r><w:rPr>%1</w:rPr><w:t xml:space=\"preserve\">%2</w:t></w:r>")
                        .arg(codeProps, xmlEscape(lines.at(i)));
        }
        if (!hasText) {
            runs = QStringLiteral("<w:r><w:rPr>%1</w:rPr><w:t xml:space=\"preserve\"></w:t></w:r>")
                       .arg(codeProps);
        }
        body_ += makeParagraph(pPr, runs);
    }

    void renderTable(const HtmlNode& tableNode, BlockCtx ctx)
    {
        std::vector<const HtmlNode*> rows;
        std::function<void(const HtmlNode&)> gatherRows = [&](const HtmlNode& n) {
            for (const HtmlNodePtr& child : n.children) {
                if (child->isText) {
                    continue;
                }
                if (child->tag == QLatin1String("tr")) {
                    rows.push_back(child.get());
                } else if (child->tag == QLatin1String("thead") || child->tag == QLatin1String("tbody")
                           || child->tag == QLatin1String("tfoot")) {
                    gatherRows(*child);
                }
            }
        };
        gatherRows(tableNode);

        std::vector<std::vector<const HtmlNode*>> cellRows;
        int colCount = 0;
        for (const HtmlNode* row : rows) {
            std::vector<const HtmlNode*> cells;
            for (const HtmlNodePtr& child : row->children) {
                if (!child->isText
                    && (child->tag == QLatin1String("th") || child->tag == QLatin1String("td"))) {
                    cells.push_back(child.get());
                }
            }
            if (cells.empty()) {
                continue;
            }
            colCount = std::max(colCount, static_cast<int>(cells.size()));
            cellRows.push_back(std::move(cells));
        }
        if (cellRows.empty() || colCount == 0) {
            return;
        }

        const int totalWidth = 9000;
        const int colWidth = totalWidth / colCount;
        QString xml;
        xml += QStringLiteral("<w:tbl><w:tblPr><w:tblW w:w=\"5000\" w:type=\"pct\"/>");
        xml += QStringLiteral(
            "<w:tblBorders><w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/>"
            "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/>"
            "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/>"
            "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/>"
            "<w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/>"
            "<w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/></w:tblBorders>");
        xml += QStringLiteral(
            "<w:tblCellMar><w:top w:w=\"60\" w:type=\"dxa\"/><w:left w:w=\"100\" w:type=\"dxa\"/>"
            "<w:bottom w:w=\"60\" w:type=\"dxa\"/><w:right w:w=\"100\" w:type=\"dxa\"/></w:tblCellMar>"
            "</w:tblPr>");
        xml += QStringLiteral("<w:tblGrid>");
        for (int c = 0; c < colCount; ++c) {
            xml += QStringLiteral("<w:gridCol w:w=\"%1\"/>").arg(colWidth);
        }
        xml += QStringLiteral("</w:tblGrid>");

        for (const auto& cells : cellRows) {
            bool headerRow = true;
            for (const HtmlNode* cell : cells) {
                if (cell->tag != QLatin1String("th")) {
                    headerRow = false;
                    break;
                }
            }
            xml += headerRow ? QStringLiteral("<w:tr><w:trPr><w:tblHeader/></w:trPr>")
                             : QStringLiteral("<w:tr>");
            for (int c = 0; c < colCount; ++c) {
                const HtmlNode* cell = c < static_cast<int>(cells.size()) ? cells[c] : nullptr;
                const bool isHeader = cell != nullptr && cell->tag == QLatin1String("th");
                QString align = cell != nullptr ? cell->attr(QStringLiteral("align")).toLower() : QString();
                if (align != QLatin1String("left") && align != QLatin1String("center")
                    && align != QLatin1String("right")) {
                    align.clear();
                }
                xml += QStringLiteral("<w:tc><w:tcPr><w:tcW w:w=\"%1\" w:type=\"dxa\"/>").arg(colWidth);
                if (isHeader) {
                    xml += QStringLiteral(
                        "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"F2F4F7\"/>");
                }
                xml += QStringLiteral("<w:vAlign w:val=\"top\"/></w:tcPr>");

                QString cellContent;
                if (cell == nullptr) {
                    cellContent = QStringLiteral("<w:p/>");
                } else {
                    std::vector<const HtmlNode*> cellKids;
                    collectChildPointers(*cell, &cellKids);
                    bool hasBlock = false;
                    for (const HtmlNode* k : cellKids) {
                        if (k != nullptr && !k->isText && isBlockHtmlTag(k->tag)) {
                            hasBlock = true;
                            break;
                        }
                    }
                    QString pPr = QStringLiteral("<w:pStyle w:val=\"TableText\"/>");
                    if (!align.isEmpty()) {
                        pPr += QStringLiteral("<w:jc w:val=\"%1\"/>").arg(align);
                    }
                    if (!hasBlock || isHeader) {
                        QString runs;
                        InlineStyle st;
                        st.bold = isHeader;
                        renderInlineList(cellKids, st, &runs);
                        if (failed_) {
                            return;
                        }
                        cellContent = makeParagraph(pPr, runs);
                    } else {
                        cellContent = renderBlocksToString(cellKids, ctx);
                        if (failed_) {
                            return;
                        }
                        if (cellContent.isEmpty()) {
                            cellContent = makeParagraph(pPr, QString());
                        }
                    }
                }
                xml += cellContent;
                xml += QStringLiteral("</w:tc>");
            }
            xml += QStringLiteral("</w:tr>");
        }
        xml += QStringLiteral("</w:tbl>\n");
        // Word 对文档末尾直接跟表格较敏感，补一个空段落保证兼容
        xml += QStringLiteral("<w:p/>\n");
        body_ += xml;
    }

    QString listParagraphProps(bool first, int numId, int level, bool isTask) const
    {
        if (isTask) {
            return QStringLiteral("<w:ind w:left=\"%1\"/>").arg(720 * (level + 1));
        }
        if (first) {
            return QStringLiteral("<w:numPr><w:ilvl w:val=\"%1\"/><w:numId w:val=\"%2\"/></w:numPr>")
                .arg(level)
                .arg(numId);
        }
        return QStringLiteral("<w:ind w:left=\"%1\"/>").arg(720 * (level + 1));
    }

    void renderList(const HtmlNode& listNode, int level, bool inQuote)
    {
        const bool ordered = listNode.tag == QLatin1String("ol");
        int start = 1;
        if (ordered) {
            bool ok = false;
            const int parsed = listNode.attr(QStringLiteral("start")).toInt(&ok);
            if (ok && parsed > 0) {
                start = parsed;
            }
        }
        const int numId = allocateNumbering(ordered, level, start);
        for (const HtmlNodePtr& childPtr : listNode.children) {
            if (failed_) {
                return;
            }
            const HtmlNode& child = *childPtr;
            if (child.isText) {
                continue;
            }
            if (child.tag == QLatin1String("ul") || child.tag == QLatin1String("ol")) {
                renderList(child, level + 1, inQuote);
                continue;
            }
            if (child.tag != QLatin1String("li")) {
                continue;
            }
            renderListItem(child, numId, level, inQuote);
        }
    }

    void renderListItem(const HtmlNode& li, int numId, int level, bool inQuote)
    {
        const bool isTask = isTaskListItem(li);
        std::vector<const HtmlNode*> pending;
        bool emittedFirst = false;
        bool emittedAny = false;

        auto flush = [&]() {
            if (pending.empty()) {
                return;
            }
            if (!hasVisibleInline(pending)) {
                pending.clear();
                return;
            }
            QString runs;
            InlineStyle st;
            renderInlineList(pending, st, &runs);
            pending.clear();
            if (failed_) {
                return;
            }
            const bool first = !emittedFirst;
            const QString pPr = listParagraphProps(first, numId, level, isTask);
            body_ += makeParagraph(pPr, runs);
            emittedFirst = true;
            emittedAny = true;
        };

        for (const HtmlNodePtr& childPtr : li.children) {
            if (failed_) {
                break;
            }
            const HtmlNode& child = *childPtr;
            if (child.isText) {
                pending.push_back(childPtr.get());
                continue;
            }
            const QString& tag = child.tag;
            if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
                continue;
            }
            if (tag == QLatin1String("p")) {
                flush();
                if (failed_) {
                    break;
                }
                std::vector<const HtmlNode*> kids;
                collectChildPointers(child, &kids);
                QString runs;
                InlineStyle st;
                renderInlineList(kids, st, &runs);
                if (failed_) {
                    break;
                }
                const bool first = !emittedFirst;
                QString pPr = listParagraphProps(first, numId, level, isTask);
                const QString align = child.attr(QStringLiteral("align")).toLower();
                if (align == QLatin1String("center") || align == QLatin1String("right")
                    || align == QLatin1String("left")) {
                    pPr += QStringLiteral("<w:jc w:val=\"%1\"/>").arg(align);
                }
                body_ += makeParagraph(pPr, runs);
                emittedFirst = true;
                emittedAny = true;
                continue;
            }
            if (tag == QLatin1String("ul") || tag == QLatin1String("ol")) {
                flush();
                if (failed_) {
                    break;
                }
                if (!emittedFirst) {
                    body_ += makeParagraph(listParagraphProps(true, numId, level, isTask), QString());
                    emittedFirst = true;
                    emittedAny = true;
                }
                renderList(child, level + 1, inQuote);
                emittedAny = true;
                continue;
            }
            if (isBlockHtmlTag(tag)) {
                flush();
                if (failed_) {
                    break;
                }
                if (!emittedFirst) {
                    body_ += makeParagraph(listParagraphProps(true, numId, level, isTask), QString());
                    emittedFirst = true;
                    emittedAny = true;
                }
                renderBlockNode(child, BlockCtx{inQuote, level + 1});
                emittedAny = true;
                continue;
            }
            pending.push_back(childPtr.get());
        }
        flush();
        if (!failed_ && !emittedAny) {
            body_ += makeParagraph(listParagraphProps(true, numId, level, isTask), QString());
        }
    }

    QString buildContentTypesXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral("<Types xmlns=\"%1\">\n").arg(QString::fromLatin1(kContentTypesNs));
        s += QStringLiteral(
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
            "<Default Extension=\"xml\" ContentType=\"application/xml\"/>\n"
            "<Default Extension=\"png\" ContentType=\"image/png\"/>\n"
            "<Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/>\n"
            "<Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>\n"
            "<Default Extension=\"gif\" ContentType=\"image/gif\"/>\n"
            "<Default Extension=\"bmp\" ContentType=\"image/bmp\"/>\n"
            "<Default Extension=\"webp\" ContentType=\"image/webp\"/>\n"
            "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>\n"
            "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>\n"
            "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>\n"
            "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>\n"
            "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>\n");
        s += QStringLiteral("</Types>\n");
        return s;
    }

    QString buildRootRelsXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral("<Relationships xmlns=\"%1\">\n").arg(QString::fromLatin1(kPackageRelNs));
        s += QStringLiteral(
                 "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>\n"
                 "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>\n"
                 "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties\" Target=\"docProps/app.xml\"/>\n");
        s += QStringLiteral("</Relationships>\n");
        return s;
    }

    QString buildDocumentRelsXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral("<Relationships xmlns=\"%1\">\n").arg(QString::fromLatin1(kPackageRelNs));
        for (const DocxRel& rel : rels_) {
            s += QStringLiteral("<Relationship Id=\"%1\" Type=\"%2\" Target=\"%3\"")
                     .arg(xmlEscape(rel.id), xmlEscape(rel.typeUrl), xmlEscape(rel.target));
            if (rel.external) {
                s += QStringLiteral(" TargetMode=\"External\"");
            }
            s += QStringLiteral("/>\n");
        }
        s += QStringLiteral("</Relationships>\n");
        return s;
    }

    QString buildNumberingXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral("<w:numbering xmlns:w=\"%1\">\n").arg(QString::fromLatin1(kWordNs));
        s += QStringLiteral("<w:abstractNum w:abstractNumId=\"0\"><w:multiLevelType w:val=\"hybridMultilevel\"/>\n");
        s += docxLevelsXml(false);
        s += QStringLiteral("</w:abstractNum>\n");
        s += QStringLiteral("<w:abstractNum w:abstractNumId=\"1\"><w:multiLevelType w:val=\"hybridMultilevel\"/>\n");
        s += docxLevelsXml(true);
        s += QStringLiteral("</w:abstractNum>\n");
        for (const DocxNumDef& def : nums_) {
            s += QStringLiteral("<w:num w:numId=\"%1\"><w:abstractNumId w:val=\"%2\"/>")
                     .arg(def.numId)
                     .arg(def.abstractId);
            if (def.abstractId == 1) {
                s += QStringLiteral(
                         "<w:lvlOverride w:ilvl=\"%1\"><w:startOverride w:val=\"%2\"/>"
                         "</w:lvlOverride>")
                         .arg(def.level)
                         .arg(def.start);
            }
            s += QStringLiteral("</w:num>\n");
        }
        s += QStringLiteral("</w:numbering>\n");
        return s;
    }

    QString buildCoreXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral(
            "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
            "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" "
            "xmlns:dcmitype=\"http://purl.org/dc/dcmitype/\" "
            "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n");
        s += QStringLiteral("<dc:title>") + xmlEscape(ctx_.title) + QStringLiteral("</dc:title>\n");
        s += QStringLiteral("<dc:creator>QingMo</dc:creator>\n");
        s += QStringLiteral("<cp:lastModifiedBy>QingMo</cp:lastModifiedBy>\n");
        s += QStringLiteral("<dcterms:created xsi:type=\"dcterms:W3CDTF\">%1</dcterms:created>\n")
                 .arg(QString::fromLatin1(kFixedIsoTime));
        s += QStringLiteral("<dcterms:modified xsi:type=\"dcterms:W3CDTF\">%1</dcterms:modified>\n")
                 .arg(QString::fromLatin1(kFixedIsoTime));
        s += QStringLiteral("</cp:coreProperties>\n");
        return s;
    }

    QString buildAppXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral(
            "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\" "
            "xmlns:vt=\"http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes\">\n"
            "<Application>QingMo</Application>\n<DocSecurity>0</DocSecurity>\n"
            "<ScaleCrop>false</ScaleCrop>\n<LinksUpToDate>false</LinksUpToDate>\n"
            "<SharedDoc>false</SharedDoc>\n<HyperlinksChanged>false</HyperlinksChanged>\n"
            "<AppVersion>0.1</AppVersion>\n</Properties>\n");
        return s;
    }

    QString buildDocumentXml() const
    {
        QString s;
        s += QString::fromLatin1(kXmlDeclaration);
        s += QStringLiteral("<w:document xmlns:w=\"%1\" xmlns:r=\"%2\" xmlns:wp=\"%3\" xmlns:a=\"%4\" xmlns:pic=\"%5\">\n")
                 .arg(QString::fromLatin1(kWordNs), QString::fromLatin1(kRelNs),
                      QString::fromLatin1(kDrawingNs), QString::fromLatin1(kDrawingMainNs),
                      QString::fromLatin1(kPictureNs));
        s += QStringLiteral("<w:body>\n");
        s += body_;
        if (!s.endsWith(QLatin1Char('\n'))) {
            s += QLatin1Char('\n');
        }
        s += QStringLiteral(
            "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1440\" w:right=\"1440\" "
            "w:bottom=\"1440\" w:left=\"1440\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/>"
            "</w:sectPr>\n</w:body>\n</w:document>\n");
        return s;
    }

    ExportContext ctx_;
    QString baseDir_;
    QVector<DocxRel> rels_;
    QHash<QString, QString> hyperlinkRels_;
    QHash<QString, int> mediaByKey_;
    QVector<DocxMedia> media_;
    QVector<DocxNumDef> nums_;
    int nextRelId_ = 1;
    int nextNumId_ = 1;
    int nextDocPrId_ = 1;
    QString body_;
    QString error_;
    bool failed_ = false;
};

// ---- EPUB 3 生成 ----

struct EpubImage {
    ImageData image;
    QString mediaPath; // 相对 OEBPS/，例如 media/image1.png
    QString id;        // img1
    bool cover = false;
};

struct EpubChapter {
    QString title;
    QString filePath; // 相对 OEBPS/，例如 Text/chapter1.xhtml
    QString id;       // chap1
    QString bodyHtml;
};

/** 清理外部 CSS：移除注释、@import、expression、外部/危险 url() 与 behavior。 */
QString sanitizeCss(const QString& css)
{
    QString out = css;
    out.remove(QRegularExpression(QStringLiteral("/\\*[\\s\\S]*?\\*/")));
    out.remove(QRegularExpression(QStringLiteral("@import\\b[^;{}]*(?:;|$)"),
                                 QRegularExpression::CaseInsensitiveOption));
    out.remove(QRegularExpression(QStringLiteral("expression\\s*\\([^)]*\\)"),
                                 QRegularExpression::CaseInsensitiveOption));

    static const QRegularExpression urlRe(QStringLiteral("url\\s*\\(([^)]*)\\)"),
                                          QRegularExpression::CaseInsensitiveOption);
    QString rebuilt;
    int last = 0;
    QRegularExpressionMatchIterator it = urlRe.globalMatch(out);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        rebuilt += out.mid(last, match.capturedStart() - last);
        const QString inner = match.captured(1).toLower();
        const bool unsafe = inner.contains(QStringLiteral("http:"))
                            || inner.contains(QStringLiteral("https:"))
                            || inner.contains(QStringLiteral("//"))
                            || inner.contains(QStringLiteral("file:"))
                            || inner.contains(QStringLiteral("javascript:"))
                            || inner.contains(QStringLiteral("vbscript:"))
                            || inner.contains(QStringLiteral("data:text/html"))
                            || inner.contains(QStringLiteral("expression"));
        rebuilt += unsafe ? QStringLiteral("none") : match.captured(0);
        last = match.capturedEnd();
    }
    rebuilt += out.mid(last);
    out = rebuilt;
    out.remove(QRegularExpression(
        QStringLiteral("(?:;\\s*)?(?:behavior|-moz-binding)\\s*:[^;}]*;?"),
        QRegularExpression::CaseInsensitiveOption));
    return out;
}

QString defaultEpubCss()
{
    return QStringLiteral(
        "body { font-family: \"Noto Serif CJK SC\", \"Microsoft YaHei\", serif; line-height: 1.7; "
        "margin: 0 auto; max-width: 760px; padding: 1em; color: #1f2328; background: #ffffff; }\n"
        "h1, h2, h3, h4, h5, h6 { line-height: 1.3; margin: 1.2em 0 0.6em; }\n"
        "pre { background: #f6f8fa; border: 1px solid #d0d7de; border-radius: 4px; padding: 0.75em; "
        "overflow-x: auto; white-space: pre-wrap; word-break: break-word; font-size: 0.9em; }\n"
        "code { font-family: \"Consolas\", \"Courier New\", monospace; background: #f6f8fa; "
        "padding: 0.1em 0.3em; border-radius: 3px; }\n"
        "pre code { background: transparent; padding: 0; }\n"
        "table { border-collapse: collapse; width: 100%; margin: 1em 0; }\n"
        "th, td { border: 1px solid #d0d7de; padding: 0.4em 0.6em; text-align: left; "
        "vertical-align: top; }\n"
        "th { background: #f6f8fa; font-weight: bold; }\n"
        "blockquote { margin: 1em 0; padding: 0.2em 1em; border-left: 4px solid #d0d7de; "
        "color: #57606a; }\n"
        "img { max-width: 100%; height: auto; }\n"
        "hr { border: none; border-top: 1px solid #d0d7de; margin: 1.5em 0; }\n"
        ".task-list { list-style: none; padding-left: 1.2em; }\n"
        ".task-list-item { list-style: none; }\n"
        ".cover-page { text-align: center; padding-top: 18%; }\n"
        ".cover-title { font-size: 2em; margin-bottom: 1em; }\n"
        ".cover-image { margin: 1.5em 0; }\n"
        ".cover-image img { max-width: 100%; max-height: 70vh; }\n"
        ".cover-author { color: #57606a; margin-top: 2em; }\n");
}

QString structuralEpubCss()
{
    return QStringLiteral(
        "pre { background: #f6f8fa; border: 1px solid #d0d7de; border-radius: 4px; padding: 0.75em; "
        "white-space: pre-wrap; word-break: break-word; font-size: 0.9em; }\n"
        "code { font-family: \"Consolas\", \"Courier New\", monospace; background: #f6f8fa; "
        "padding: 0.1em 0.3em; border-radius: 3px; }\n"
        "pre code { background: transparent; padding: 0; }\n"
        "table { border-collapse: collapse; width: 100%; margin: 1em 0; }\n"
        "th, td { border: 1px solid #d0d7de; padding: 0.4em 0.6em; text-align: left; "
        "vertical-align: top; }\n"
        "th { background: #f6f8fa; font-weight: bold; }\n"
        "blockquote { margin: 1em 0; padding: 0.2em 1em; border-left: 4px solid #d0d7de; "
        "color: #57606a; }\n"
        "img { max-width: 100%; height: auto; }\n"
        "hr { border: none; border-top: 1px solid #d0d7de; margin: 1.5em 0; }\n"
        ".task-list { list-style: none; padding-left: 1.2em; }\n"
        ".task-list-item { list-style: none; }\n"
        ".cover-page { text-align: center; padding-top: 18%; }\n"
        ".cover-title { font-size: 2em; margin-bottom: 1em; }\n"
        ".cover-image { margin: 1.5em 0; }\n"
        ".cover-image img { max-width: 100%; max-height: 70vh; }\n"
        ".cover-author { color: #57606a; margin-top: 2em; }\n");
}

QString deterministicUuid(const QString& seed)
{
    const QByteArray hash = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha1).toHex();
    const QString hex = QString::fromLatin1(hash.left(32));
    return QStringLiteral("urn:uuid:%1-%2-%3-%4-%5")
        .arg(hex.mid(0, 8), hex.mid(8, 4), hex.mid(12, 4), hex.mid(16, 4), hex.mid(20, 12));
}

bool isSafeEpubHref(const QString& href)
{
    const QString lower = href.trimmed().toLower();
    if (lower.isEmpty()) {
        return false;
    }
    if (lower.startsWith(QStringLiteral("javascript:")) || lower.startsWith(QStringLiteral("vbscript:"))
        || lower.startsWith(QStringLiteral("data:"))) {
        return false;
    }
    return true;
}

QString cleanHeadingTitle(const QString& raw)
{
    QString title = raw.trimmed();
    title.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    return title;
}

bool isHeadingTag(const QString& tag, int* levelOut = nullptr)
{
    if (tag.size() == 2 && tag.at(0) == QLatin1Char('h') && tag.at(1) >= QLatin1Char('1')
        && tag.at(1) <= QLatin1Char('6')) {
        if (levelOut != nullptr) {
            *levelOut = tag.at(1).unicode() - QLatin1Char('0').unicode();
        }
        return true;
    }
    return false;
}

QString xhtmlDocument(const QString& title, const QString& body, const QString& cssHref,
                      const QString& bodyClass = QString())
{
    QString s;
    s += QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n");
    s += QStringLiteral(
        "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" "
        "xml:lang=\"zh-CN\" lang=\"zh-CN\">\n");
    s += QStringLiteral("<head>\n<meta charset=\"utf-8\"/>\n<title>") + xmlEscape(title)
         + QStringLiteral("</title>\n");
    s += QStringLiteral("<link rel=\"stylesheet\" type=\"text/css\" href=\"") + xmlEscape(cssHref)
         + QStringLiteral("\"/>\n");
    s += QStringLiteral("</head>\n<body");
    if (!bodyClass.isEmpty()) {
        s += QStringLiteral(" class=\"") + xmlEscape(bodyClass) + QStringLiteral("\"");
    }
    s += QStringLiteral(">\n");
    s += body;
    if (!body.isEmpty() && !body.endsWith(QLatin1Char('\n'))) {
        s += QLatin1Char('\n');
    }
    s += QStringLiteral("</body>\n</html>\n");
    return s;
}

class EpubWriter
{
public:
    explicit EpubWriter(const ExportContext& ctx)
        : ctx_(ctx)
        , baseDir_(localBaseDirectory(ctx.baseUrl))
    {
    }

    bool build(const QString& markdown, const QString& html, QByteArray* outBytes, QString* error)
    {
        if (markdown.trimmed().isEmpty()) {
            setError(error, QStringLiteral("Markdown 内容为空，无法导出 EPUB"));
            return false;
        }
        markdown_ = markdown;

        HtmlParser parser;
        HtmlNodePtr root = parser.parse(html);
        std::vector<const HtmlNode*> top;
        for (const HtmlNodePtr& child : root->children) {
            if (child->isText) {
                if (!child->text.trimmed().isEmpty()) {
                    top.push_back(child.get());
                }
                continue;
            }
            if (child->tag == QLatin1String("script") || child->tag == QLatin1String("style")) {
                continue;
            }
            top.push_back(child.get());
        }

        // 书名：优先 ctx.title，否则取首个标题文本，最后兜底
        metaTitle_ = cleanHeadingTitle(ctx_.title);
        if (metaTitle_.isEmpty()) {
            for (const HtmlNode* node : top) {
                if (node != nullptr && !node->isText && isHeadingTag(node->tag)) {
                    metaTitle_ = cleanHeadingTitle(nodeText(*node));
                    if (!metaTitle_.isEmpty()) {
                        break;
                    }
                }
            }
        }
        if (metaTitle_.isEmpty()) {
            metaTitle_ = QStringLiteral("未命名文档");
        }

        // 按最高级标题拆分章节；无标题则单章
        struct RawChapter {
            QString title;
            std::vector<const HtmlNode*> blocks;
        };
        std::vector<RawChapter> rawChapters;
        int minHeadingLevel = 7;
        for (const HtmlNode* node : top) {
            int level = 0;
            if (node != nullptr && !node->isText && isHeadingTag(node->tag, &level)) {
                minHeadingLevel = std::min(minHeadingLevel, level);
            }
        }
        if (minHeadingLevel <= 6) {
            int firstHeading = -1;
            for (int i = 0; i < static_cast<int>(top.size()); ++i) {
                int level = 0;
                if (!top[static_cast<size_t>(i)]->isText
                    && isHeadingTag(top[static_cast<size_t>(i)]->tag, &level)
                    && level == minHeadingLevel) {
                    firstHeading = i;
                    break;
                }
            }
            if (firstHeading > 0) {
                RawChapter preface;
                preface.title = QStringLiteral("前言");
                for (int i = 0; i < firstHeading; ++i) {
                    preface.blocks.push_back(top[static_cast<size_t>(i)]);
                }
                if (!preface.blocks.empty()) {
                    rawChapters.push_back(std::move(preface));
                }
            }
            RawChapter current;
            bool hasCurrent = false;
            for (int i = std::max(0, firstHeading); i < static_cast<int>(top.size()); ++i) {
                const HtmlNode* node = top[static_cast<size_t>(i)];
                int level = 0;
                if (!node->isText && isHeadingTag(node->tag, &level) && level == minHeadingLevel) {
                    if (hasCurrent) {
                        rawChapters.push_back(std::move(current));
                        current = RawChapter();
                        hasCurrent = false;
                    }
                    current.title = cleanHeadingTitle(nodeText(*node));
                    if (current.title.isEmpty()) {
                        current.title = QStringLiteral("未命名章节");
                    }
                    current.blocks.push_back(node);
                    hasCurrent = true;
                    continue;
                }
                if (!hasCurrent) {
                    current.title = QStringLiteral("前言");
                    hasCurrent = true;
                }
                current.blocks.push_back(node);
            }
            if (hasCurrent) {
                rawChapters.push_back(std::move(current));
            }
        }
        if (rawChapters.empty()) {
            RawChapter single;
            if (!ctx_.title.trimmed().isEmpty()) {
                single.title = cleanHeadingTitle(ctx_.title);
            } else {
                single.title = QStringLiteral("正文");
            }
            single.blocks = top;
            rawChapters.push_back(std::move(single));
        }

        // 渲染章节 XHTML 正文（同时收集内嵌图片）
        for (size_t i = 0; i < rawChapters.size(); ++i) {
            EpubChapter chapter;
            chapter.title = rawChapters[i].title;
            chapter.id = QStringLiteral("chap%1").arg(i + 1);
            chapter.filePath = QStringLiteral("Text/chapter%1.xhtml").arg(i + 1);
            QString body;
            serializeFlow(rawChapters[i].blocks, &body);
            if (failed_) {
                setError(error, error_.isEmpty() ? QStringLiteral("EPUB 生成失败") : error_);
                return false;
            }
            if (ctx_.theme != nullptr) {
                const int fontPt = ctx_.themeFontPt > 0 ? ctx_.themeFontPt : 11;
                body = applyThemeHtmlStructure(body, *ctx_.theme, fontPt);
            }
            if (body.trimmed().isEmpty()) {
                body = QStringLiteral("<p></p>\n");
            }
            chapter.bodyHtml = body;
            chapters_.append(chapter);
        }
        if (chapters_.isEmpty()) {
            EpubChapter fallback;
            fallback.title = metaTitle_;
            fallback.id = QStringLiteral("chap1");
            fallback.filePath = QStringLiteral("Text/chapter1.xhtml");
            fallback.bodyHtml = QStringLiteral("<p></p>\n");
            chapters_.append(fallback);
        }

        // 封面：有内嵌图片时用第一张图作为封面图，否则纯标题页
        if (!images_.isEmpty()) {
            images_[0].cover = true;
        }
        QString coverBody;
        coverBody += QStringLiteral("<div class=\"cover-page\">\n");
        coverBody += QStringLiteral("<h1 class=\"cover-title\">") + xmlEscape(metaTitle_)
                     + QStringLiteral("</h1>\n");
        if (!images_.isEmpty()) {
            coverBody += QStringLiteral("<div class=\"cover-image\"><img src=\"../")
                        + xmlEscape(images_.first().mediaPath)
                        + QStringLiteral("\" alt=\"封面\"/></div>\n");
        }
        coverBody += QStringLiteral("<p class=\"cover-author\">QingMo</p>\n</div>\n");
        const QString coverXhtml = xhtmlDocument(QStringLiteral("封面"), coverBody,
                                                 QStringLiteral("../styles/style.css"),
                                                 QStringLiteral("cover"));

        // 导航文档
        QString navBody;
        navBody += QStringLiteral("<nav epub:type=\"toc\" id=\"toc\">\n<h1>目录</h1>\n<ol>\n");
        navBody += QStringLiteral("<li><a href=\"Text/cover.xhtml\">封面</a></li>\n");
        for (const EpubChapter& chapter : chapters_) {
            navBody += QStringLiteral("<li><a href=\"%1\">%2</a></li>\n")
                           .arg(xmlEscape(chapter.filePath), xmlEscape(chapter.title));
        }
        navBody += QStringLiteral("</ol>\n</nav>\n");
        navBody += QStringLiteral(
            "<nav epub:type=\"landmarks\" hidden=\"hidden\">\n<ol>\n"
            "<li><a epub:type=\"cover\" href=\"Text/cover.xhtml\">封面</a></li>\n"
            "<li><a epub:type=\"bodymatter\" href=\"");
        navBody += xmlEscape(chapters_.first().filePath);
        navBody += QStringLiteral("\">正文</a></li>\n</ol>\n</nav>\n");
        const QString navXhtml = xhtmlDocument(QStringLiteral("目录"), navBody,
                                               QStringLiteral("styles/style.css"));

        // OPF 包清单
        QString opf;
        opf += QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        opf += QStringLiteral(
            "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
            "unique-identifier=\"pub-id\" xml:lang=\"zh-CN\">\n");
        opf += QStringLiteral("<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n");
        opf += QStringLiteral("<dc:identifier id=\"pub-id\">")
               + xmlEscape(deterministicUuid(markdown_ + QLatin1Char('|') + metaTitle_))
               + QStringLiteral("</dc:identifier>\n");
        opf += QStringLiteral("<dc:title>") + xmlEscape(metaTitle_) + QStringLiteral("</dc:title>\n");
        opf += QStringLiteral("<dc:language>zh-CN</dc:language>\n");
        opf += QStringLiteral("<dc:creator>QingMo</dc:creator>\n");
        opf += QStringLiteral("<meta property=\"dcterms:modified\">%1</meta>\n")
                   .arg(QString::fromLatin1(kFixedIsoTime));
        opf += QStringLiteral("</metadata>\n<manifest>\n");
        opf += QStringLiteral(
            "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" "
            "properties=\"nav\"/>\n");
        opf += QStringLiteral("<item id=\"css\" href=\"styles/style.css\" media-type=\"text/css\"/>\n");
        opf += QStringLiteral(
            "<item id=\"cover\" href=\"Text/cover.xhtml\" media-type=\"application/xhtml+xml\"/>\n");
        for (const EpubChapter& chapter : chapters_) {
            opf += QStringLiteral(
                       "<item id=\"%1\" href=\"%2\" media-type=\"application/xhtml+xml\"/>\n")
                       .arg(xmlEscape(chapter.id), xmlEscape(chapter.filePath));
        }
        for (const EpubImage& image : images_) {
            opf += QStringLiteral("<item id=\"%1\" href=\"%2\" media-type=\"%3\"")
                       .arg(xmlEscape(image.id), xmlEscape(image.mediaPath),
                            xmlEscape(image.image.mime));
            if (image.cover) {
                opf += QStringLiteral(" properties=\"cover-image\"");
            }
            opf += QStringLiteral("/>\n");
        }
        opf += QStringLiteral("</manifest>\n<spine>\n");
        opf += QStringLiteral("<itemref idref=\"cover\"/>\n");
        for (const EpubChapter& chapter : chapters_) {
            opf += QStringLiteral("<itemref idref=\"%1\"/>\n").arg(xmlEscape(chapter.id));
        }
        opf += QStringLiteral("</spine>\n</package>\n");

        const QString containerXml = QStringLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
            "  <rootfiles>\n"
            "    <rootfile full-path=\"OEBPS/content.opf\" "
            "media-type=\"application/oebps-package+xml\"/>\n"
            "  </rootfiles>\n"
            "</container>\n");

        const QString sourceCss = (!ctx_.css.trimmed().isEmpty() || ctx_.theme == nullptr)
                                      ? ctx_.css
                                      : ctx_.theme->previewCss(ctx_.themeFontPt > 0 ? ctx_.themeFontPt : 11);
        const QString sanitized = sanitizeCss(sourceCss);
        QString css;
        if (sanitized.trimmed().isEmpty()) {
            css = defaultEpubCss();
        } else {
            css = sanitized.trimmed() + QLatin1Char('\n') + structuralEpubCss();
        }
        if (!css.endsWith(QLatin1Char('\n'))) {
            css += QLatin1Char('\n');
        }
        if (ctx_.theme != nullptr) {
            const QString themeCss = themeExportCss(*ctx_.theme);
            if (!themeCss.isEmpty()) {
                css += themeCss;
            }
        }

        ZipArchive zip;
        bool ok = true;
        // EPUB 规范：mimetype 必须是第一项、不压缩、无额外字段
        ok = ok && zip.add(QStringLiteral("mimetype"), QByteArrayLiteral("application/epub+zip"));
        ok = ok && zip.add(QStringLiteral("META-INF/container.xml"), containerXml.toUtf8());
        ok = ok && zip.add(QStringLiteral("OEBPS/content.opf"), opf.toUtf8());
        ok = ok && zip.add(QStringLiteral("OEBPS/nav.xhtml"), navXhtml.toUtf8());
        ok = ok && zip.add(QStringLiteral("OEBPS/styles/style.css"), css.toUtf8());
        ok = ok && zip.add(QStringLiteral("OEBPS/Text/cover.xhtml"), coverXhtml.toUtf8());
        for (const EpubChapter& chapter : chapters_) {
            const QString chapterXhtml = xhtmlDocument(
                chapter.title, chapter.bodyHtml, QStringLiteral("../styles/style.css"));
            ok = ok && zip.add(QStringLiteral("OEBPS/") + chapter.filePath, chapterXhtml.toUtf8());
        }
        for (const EpubImage& image : images_) {
            ok = ok && zip.add(QStringLiteral("OEBPS/") + image.mediaPath, image.image.bytes);
        }
        if (!ok) {
            setError(error, QStringLiteral("EPUB 打包失败：条目数量或大小超出限制"));
            return false;
        }
        if (outBytes != nullptr) {
            *outBytes = zip.build();
        }
        return true;
    }

private:
    QString addImage(const ImageData& data)
    {
        const QByteArray hash = QCryptographicHash::hash(data.bytes, QCryptographicHash::Sha1).toHex();
        const QString key = QString::fromLatin1(hash) + QLatin1Char('|') + data.ext;
        const auto it = imageByKey_.constFind(key);
        if (it != imageByKey_.constEnd()) {
            return QStringLiteral("../") + images_.at(it.value()).mediaPath;
        }
        EpubImage image;
        image.image = data;
        image.mediaPath = QStringLiteral("media/image%1.%2").arg(images_.size() + 1).arg(data.ext);
        image.id = QStringLiteral("img%1").arg(images_.size() + 1);
        images_.append(image);
        imageByKey_.insert(key, images_.size() - 1);
        return QStringLiteral("../") + image.mediaPath;
    }

    QString resolveEpubImageTag(const HtmlNode& node)
    {
        const QString src = node.attr(QStringLiteral("src"));
        const QString alt = node.attr(QStringLiteral("alt"));
        const ImageLoadResult res = resolveImage(src, baseDir_, ImageTarget::Epub);
        if (res.status == ImageLoadStatus::Error) {
            failed_ = true;
            error_ = res.error.isEmpty() ? QStringLiteral("图片解析失败") : res.error;
            return QString();
        }
        if (res.status == ImageLoadStatus::Ok) {
            const QString href = addImage(res.image);
            bool wOk = false;
            bool hOk = false;
            const int attrW = node.attr(QStringLiteral("width")).trimmed().toInt(&wOk);
            const int attrH = node.attr(QStringLiteral("height")).trimmed().toInt(&hOk);
            QString dims;
            if (wOk && hOk && attrW > 0 && attrH > 0) {
                dims = QStringLiteral(" width=\"%1\" height=\"%2\"").arg(attrW).arg(attrH);
            }
            return QStringLiteral("<img src=\"") + xmlEscape(href) + QStringLiteral("\" alt=\"")
                   + xmlEscape(alt) + QStringLiteral("\"") + dims + QStringLiteral("/>");
        }
        if (res.status == ImageLoadStatus::Remote) {
            return QStringLiteral("<img src=\"") + xmlEscape(res.remoteSrc)
                   + QStringLiteral("\" alt=\"") + xmlEscape(alt)
                   + QStringLiteral("\" class=\"remote-image\"/>");
        }
        return QString();
    }

    void appendTextWithBreaks(const QString& text, QString* out) const
    {
        QString normalized = text;
        normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        const QStringList parts = normalized.split(QLatin1Char('\n'));
        for (int i = 0; i < parts.size(); ++i) {
            if (i > 0) {
                *out += QStringLiteral("<br/>");
            }
            if (!parts.at(i).isEmpty()) {
                *out += xmlEscape(parts.at(i));
            }
        }
    }

    void serializeInlineNode(const HtmlNode& node, QString* out)
    {
        if (failed_) {
            return;
        }
        if (node.isText) {
            appendTextWithBreaks(node.text, out);
            return;
        }
        const QString& tag = node.tag;
        if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
            return;
        }
        if (tag == QLatin1String("br")) {
            *out += QStringLiteral("<br/>");
            return;
        }
        if (tag == QLatin1String("img")) {
            *out += resolveEpubImageTag(node);
            return;
        }
        if (tag == QLatin1String("a")) {
            const QString href = node.attr(QStringLiteral("href")).trimmed();
            if (isSafeEpubHref(href)) {
                *out += QStringLiteral("<a href=\"") + xmlEscape(href) + QStringLiteral("\">");
                for (const HtmlNodePtr& child : node.children) {
                    serializeInlineNode(*child, out);
                }
                *out += QStringLiteral("</a>");
            } else {
                for (const HtmlNodePtr& child : node.children) {
                    serializeInlineNode(*child, out);
                }
            }
            return;
        }
        QString outTag;
        if (tag == QLatin1String("strong") || tag == QLatin1String("b")) {
            outTag = QStringLiteral("strong");
        } else if (tag == QLatin1String("em") || tag == QLatin1String("i")) {
            outTag = QStringLiteral("em");
        } else if (tag == QLatin1String("s") || tag == QLatin1String("del")
                   || tag == QLatin1String("strike")) {
            outTag = QStringLiteral("s");
        } else if (tag == QLatin1String("u") || tag == QLatin1String("ins")) {
            outTag = QStringLiteral("u");
        } else if (tag == QLatin1String("code") || tag == QLatin1String("kbd")) {
            outTag = QStringLiteral("code");
        } else if (tag == QLatin1String("sup") || tag == QLatin1String("sub")
                   || tag == QLatin1String("mark") || tag == QLatin1String("small")
                   || tag == QLatin1String("span")) {
            outTag = tag;
        }
        if (!outTag.isEmpty()) {
            *out += QLatin1Char('<') + outTag;
            if (tag == QLatin1String("span")) {
                const QString cls = node.attr(QStringLiteral("class")).trimmed();
                if (!cls.isEmpty()) {
                    *out += QStringLiteral(" class=\"") + xmlEscape(cls) + QStringLiteral("\"");
                }
            }
            *out += QLatin1Char('>');
            for (const HtmlNodePtr& child : node.children) {
                serializeInlineNode(*child, out);
            }
            *out += QStringLiteral("</") + outTag + QLatin1Char('>');
            return;
        }
        for (const HtmlNodePtr& child : node.children) {
            serializeInlineNode(*child, out);
        }
    }

    void serializeInlineListNodes(const std::vector<const HtmlNode*>& nodes, QString* out)
    {
        for (const HtmlNode* node : nodes) {
            if (failed_) {
                return;
            }
            if (node != nullptr) {
                serializeInlineNode(*node, out);
            }
        }
    }

    void serializeInlineChildren(const HtmlNode& node, QString* out)
    {
        for (const HtmlNodePtr& child : node.children) {
            if (failed_) {
                return;
            }
            serializeInlineNode(*child, out);
        }
    }

    void serializeFlow(const std::vector<const HtmlNode*>& nodes, QString* out)
    {
        std::vector<const HtmlNode*> pending;
        auto flush = [&]() {
            if (pending.empty()) {
                return;
            }
            if (hasVisibleInline(pending)) {
                QString content;
                serializeInlineListNodes(pending, &content);
                if (!failed_ && !content.isEmpty()) {
                    *out += QStringLiteral("<p>") + content + QStringLiteral("</p>\n");
                }
            }
            pending.clear();
        };
        for (const HtmlNode* node : nodes) {
            if (failed_ || node == nullptr) {
                break;
            }
            if (node->isText) {
                pending.push_back(node);
                continue;
            }
            const QString& tag = node->tag;
            if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
                continue;
            }
            if (isBlockHtmlTag(tag)) {
                flush();
                if (failed_) {
                    break;
                }
                serializeBlockNode(*node, out);
            } else {
                pending.push_back(node);
            }
        }
        flush();
    }

    /** 列表项 / 表格单元格内容：内联节点直接输出，块级节点递归序列化。 */
    void serializeBlockOrInlineContent(const HtmlNode& container, QString* out)
    {
        std::vector<const HtmlNode*> pending;
        auto flush = [&]() {
            if (pending.empty()) {
                return;
            }
            if (hasVisibleInline(pending)) {
                serializeInlineListNodes(pending, out);
            }
            pending.clear();
        };
        for (const HtmlNodePtr& child : container.children) {
            if (failed_) {
                return;
            }
            if (child->isText) {
                pending.push_back(child.get());
                continue;
            }
            const QString& tag = child->tag;
            if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
                continue;
            }
            if (isBlockHtmlTag(tag)) {
                flush();
                if (failed_) {
                    return;
                }
                serializeBlockNode(*child, out);
            } else {
                pending.push_back(child.get());
            }
        }
        flush();
    }

    void serializeTableRow(const HtmlNode& row, QString* out)
    {
        *out += QStringLiteral("<tr>\n");
        for (const HtmlNodePtr& cell : row.children) {
            if (cell->isText) {
                continue;
            }
            if (cell->tag != QLatin1String("th") && cell->tag != QLatin1String("td")) {
                continue;
            }
            const QString align = cell->attr(QStringLiteral("align")).toLower();
            *out += QLatin1Char('<') + cell->tag;
            if (align == QLatin1String("left") || align == QLatin1String("center")
                || align == QLatin1String("right")) {
                *out += QStringLiteral(" style=\"text-align:") + align + QStringLiteral("\"");
            }
            *out += QLatin1Char('>');
            serializeBlockOrInlineContent(*cell, out);
            if (failed_) {
                return;
            }
            *out += QStringLiteral("</") + cell->tag + QStringLiteral(">\n");
        }
        *out += QStringLiteral("</tr>\n");
    }

    void serializeTable(const HtmlNode& table, QString* out)
    {
        *out += QStringLiteral("<table>\n");
        for (const HtmlNodePtr& child : table.children) {
            if (failed_) {
                return;
            }
            if (child->isText) {
                continue;
            }
            if (child->tag == QLatin1String("thead") || child->tag == QLatin1String("tbody")
                || child->tag == QLatin1String("tfoot")) {
                *out += QLatin1Char('<') + child->tag + QStringLiteral(">\n");
                for (const HtmlNodePtr& row : child->children) {
                    if (!row->isText && row->tag == QLatin1String("tr")) {
                        serializeTableRow(*row, out);
                        if (failed_) {
                            return;
                        }
                    }
                }
                *out += QStringLiteral("</") + child->tag + QStringLiteral(">\n");
            } else if (child->tag == QLatin1String("tr")) {
                serializeTableRow(*child, out);
                if (failed_) {
                    return;
                }
            }
        }
        *out += QStringLiteral("</table>\n");
    }

    QString findCodeLangClass(const HtmlNode& pre) const
    {
        static const QRegularExpression langRe(QStringLiteral("^language-[A-Za-z0-9_+.#-]+$"));
        std::function<QString(const HtmlNode&)> search = [&](const HtmlNode& n) -> QString {
            if (n.isText) {
                return QString();
            }
            if (n.tag == QLatin1String("code")) {
                const QString cls = n.attr(QStringLiteral("class")).trimmed();
                if (langRe.match(cls).hasMatch()) {
                    return cls;
                }
            }
            for (const HtmlNodePtr& child : n.children) {
                const QString found = search(*child);
                if (!found.isEmpty()) {
                    return found;
                }
            }
            return QString();
        };
        return search(pre);
    }

    void serializeList(const HtmlNode& listNode, QString* out)
    {
        const bool ordered = listNode.tag == QLatin1String("ol");
        bool hasTask = false;
        for (const HtmlNodePtr& child : listNode.children) {
            if (!child->isText && child->tag == QLatin1String("li") && isTaskListItem(*child)) {
                hasTask = true;
                break;
            }
        }
        if (ordered) {
            *out += QStringLiteral("<ol");
            const QString startAttr = listNode.attr(QStringLiteral("start")).trimmed();
            bool ok = false;
            const int start = startAttr.toInt(&ok);
            if (ok && start != 1 && start > 0) {
                *out += QStringLiteral(" start=\"%1\"").arg(start);
            }
            if (hasTask) {
                *out += QStringLiteral(" class=\"task-list\"");
            }
            *out += QStringLiteral(">\n");
        } else {
            *out += hasTask ? QStringLiteral("<ul class=\"task-list\">\n") : QStringLiteral("<ul>\n");
        }
        for (const HtmlNodePtr& child : listNode.children) {
            if (failed_) {
                return;
            }
            if (child->isText) {
                continue;
            }
            if (child->tag == QLatin1String("ul") || child->tag == QLatin1String("ol")) {
                serializeList(*child, out);
                continue;
            }
            if (child->tag != QLatin1String("li")) {
                continue;
            }
            const bool task = isTaskListItem(*child);
            *out += task ? QStringLiteral("<li class=\"task-list-item\">")
                         : QStringLiteral("<li>");
            serializeBlockOrInlineContent(*child, out);
            if (failed_) {
                return;
            }
            *out += QStringLiteral("</li>\n");
        }
        *out += ordered ? QStringLiteral("</ol>\n") : QStringLiteral("</ul>\n");
    }

    void serializeBlockNode(const HtmlNode& node, QString* out)
    {
        if (failed_) {
            return;
        }
        if (node.isText) {
            if (!node.text.trimmed().isEmpty()) {
                *out += QStringLiteral("<p>");
                appendTextWithBreaks(node.text, out);
                *out += QStringLiteral("</p>\n");
            }
            return;
        }
        const QString& tag = node.tag;
        if (tag == QLatin1String("script") || tag == QLatin1String("style")) {
            return;
        }
        int headingLevel = 0;
        if (isHeadingTag(tag, &headingLevel)) {
            const QString name = QStringLiteral("h%1").arg(headingLevel);
            *out += QLatin1Char('<') + name + QLatin1Char('>');
            serializeInlineChildren(node, out);
            *out += QStringLiteral("</") + name + QStringLiteral(">\n");
            return;
        }
        if (tag == QLatin1String("p")) {
            const QString align = node.attr(QStringLiteral("align")).toLower();
            *out += QStringLiteral("<p");
            if (align == QLatin1String("left") || align == QLatin1String("center")
                || align == QLatin1String("right")) {
                *out += QStringLiteral(" style=\"text-align:") + align + QStringLiteral("\"");
            }
            *out += QLatin1Char('>');
            serializeInlineChildren(node, out);
            *out += QStringLiteral("</p>\n");
            return;
        }
        if (tag == QLatin1String("blockquote")) {
            *out += QStringLiteral("<blockquote>\n");
            std::vector<const HtmlNode*> kids;
            collectChildPointers(node, &kids);
            serializeFlow(kids, out);
            *out += QStringLiteral("</blockquote>\n");
            return;
        }
        if (tag == QLatin1String("ul") || tag == QLatin1String("ol")) {
            serializeList(node, out);
            return;
        }
        if (tag == QLatin1String("pre")) {
            const QString codeClass = findCodeLangClass(node);
            QString codeText = nodeText(node);
            codeText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            codeText.replace(QLatin1Char('\r'), QLatin1Char('\n'));
            *out += QStringLiteral("<pre><code");
            if (!codeClass.isEmpty()) {
                *out += QStringLiteral(" class=\"") + xmlEscape(codeClass) + QStringLiteral("\"");
            }
            *out += QLatin1Char('>');
            *out += xmlEscape(codeText);
            *out += QStringLiteral("</code></pre>\n");
            return;
        }
        if (tag == QLatin1String("table")) {
            serializeTable(node, out);
            return;
        }
        if (tag == QLatin1String("hr")) {
            *out += QStringLiteral("<hr/>\n");
            return;
        }
        if (tag == QLatin1String("br")) {
            *out += QStringLiteral("<br/>\n");
            return;
        }
        if (tag == QLatin1String("img")) {
            *out += QStringLiteral("<p>") + resolveEpubImageTag(node) + QStringLiteral("</p>\n");
            return;
        }
        if (isBlockHtmlTag(tag)) {
            *out += QStringLiteral("<div>\n");
            std::vector<const HtmlNode*> kids;
            collectChildPointers(node, &kids);
            serializeFlow(kids, out);
            *out += QStringLiteral("</div>\n");
            return;
        }
        // 兜底按内联段落输出
        *out += QStringLiteral("<p>");
        serializeInlineNode(node, out);
        *out += QStringLiteral("</p>\n");
    }

    ExportContext ctx_;
    QString baseDir_;
    QString markdown_;
    QString metaTitle_;
    QHash<QString, int> imageByKey_;
    QVector<EpubImage> images_;
    QVector<EpubChapter> chapters_;
    QString error_;
    bool failed_ = false;
};

} // namespace

bool buildDocx(const QString& markdown, const QString& html, const ExportContext& ctx,
               QByteArray* outBytes, QString* error)
{
    clearError(error);
    DocxWriter writer(ctx);
    const bool ok = writer.build(markdown, html, outBytes, error);
    if (ok) {
        clearError(error);
    } else if (error != nullptr && error->isEmpty()) {
        *error = QStringLiteral("Word 文档生成失败");
    }
    return ok;
}

bool buildEpub(const QString& markdown, const QString& html, const ExportContext& ctx,
               QByteArray* outBytes, QString* error)
{
    clearError(error);
    EpubWriter writer(ctx);
    const bool ok = writer.build(markdown, html, outBytes, error);
    if (ok) {
        clearError(error);
    } else if (error != nullptr && error->isEmpty()) {
        *error = QStringLiteral("EPUB 生成失败");
    }
    return ok;
}

} // namespace office
} // namespace qingmo
