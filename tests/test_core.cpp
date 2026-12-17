// QingMo - 核心逻辑单元测试（编码 / 换行 / 标题 / 统计 / Markdown 渲染）
#include "core/htmltomarkdown.h"
#include "core/markdownrenderer.h"
#include "core/syntaxhighlight.h"
#include "core/textfile.h"

#include <QTextCodec>
#include <QtTest>

using namespace qingmo;

class TestCore : public QObject
{
    Q_OBJECT

private slots:
    void decodeUtf8CrLf();
    void decodeUtf8Bom();
    void decodeUtf16();
    void decodeGb18030();
    void binaryDetection();
    void encodeRoundTrip();
    void headingsBasic();
    void headingsIgnoreFence();
    void headingsClosingHashes();
    void statsChineseEnglish();
    void renderGfm();
    void renderTaskListAndStrike();
    void renderEscapesHtml();
    void renderWikiLinks();
    void renderMathSpans();
    void renderHighlight();
    void findTaskListLinesAndLinks();
    void renderFootnotesBasic();
    void renderFootnotesEdgeCases();
    void renderInlineHtmlStyles();
    void renderHtmlSanitizeAndDegrade();
    void renderFrontMatterOmitted();
    void htmlToMarkdownBlocks();
    void htmlToMarkdownWord();
    void htmlToMarkdownTables();
    void htmlToMarkdownEdgeCases();
    void renderTocAndAnchors();
    void renderCallouts();
    void renderImageSizeSyntax();
    void renderCodeHighlight();
};

void TestCore::decodeUtf8CrLf()
{
    const QByteArray bytes("第一行\r\nsecond line\r\n");
    const LoadResult r = decodeText(bytes);
    QVERIFY(r.ok);
    QCOMPARE(r.data.text, QStringLiteral("第一行\nsecond line\n"));
    QCOMPARE(r.data.encoding, Encoding::Utf8);
    QCOMPARE(r.data.eol, Eol::CrLf);
    QVERIFY(!r.data.mixedEol);
}

void TestCore::decodeUtf8Bom()
{
    QByteArray bytes("\xEF\xBB\xBF", 3);
    bytes.append(QStringLiteral("标题\n").toUtf8());
    const LoadResult r = decodeText(bytes);
    QVERIFY(r.ok);
    QCOMPARE(r.data.encoding, Encoding::Utf8Bom);
    QCOMPARE(r.data.text, QStringLiteral("标题\n"));
}

void TestCore::decodeUtf16()
{
    const QString src = QStringLiteral("你好\n世界\n");
    const QByteArray le = QByteArray("\xFF\xFE", 2)
                          + QTextCodec::codecForName("UTF-16LE")->fromUnicode(src);
    const LoadResult rle = decodeText(le);
    QVERIFY(rle.ok);
    QCOMPARE(rle.data.encoding, Encoding::Utf16Le);
    QCOMPARE(rle.data.text, src);

    const QByteArray be = QByteArray("\xFE\xFF", 2)
                          + QTextCodec::codecForName("UTF-16BE")->fromUnicode(src);
    const LoadResult rbe = decodeText(be);
    QVERIFY(rbe.ok);
    QCOMPARE(rbe.data.encoding, Encoding::Utf16Be);
    QCOMPARE(rbe.data.text, src);
}

void TestCore::decodeGb18030()
{
    QTextCodec* codec = QTextCodec::codecForName("GB18030");
    if (!codec) {
        QSKIP("当前 Qt 未提供 GB18030 编解码器");
    }
    const QString src = QStringLiteral("中文内容\n");
    const LoadResult r = decodeText(codec->fromUnicode(src));
    QVERIFY(r.ok);
    QCOMPARE(r.data.encoding, Encoding::Gb18030);
    QCOMPARE(r.data.text, src);
}

void TestCore::binaryDetection()
{
    QVERIFY(isProbablyBinary(QByteArray("abc\0def", 7)));
    QVERIFY(!isProbablyBinary(QByteArray("plain utf8 文本")));
    const QByteArray le("\xFF\xFE", 2);
    QVERIFY(!isProbablyBinary(le));
    const LoadResult r = decodeText(QByteArray("abc\0def", 7));
    QVERIFY(!r.ok);
    QVERIFY(r.binary);
}

void TestCore::encodeRoundTrip()
{
    TextFileData data;
    data.text = QStringLiteral("你好\n世界\n");
    data.encoding = Encoding::Utf8Bom;
    data.eol = Eol::CrLf;
    const QByteArray bytes = encodeText(data);
    QVERIFY(bytes.startsWith("\xEF\xBB\xBF"));
    const LoadResult r = decodeText(bytes);
    QVERIFY(r.ok);
    QCOMPARE(r.data.text, data.text);
    QCOMPARE(r.data.encoding, Encoding::Utf8Bom);
    QCOMPARE(r.data.eol, Eol::CrLf);

    data.encoding = Encoding::Utf16Le;
    data.eol = Eol::Lf;
    const LoadResult r2 = decodeText(encodeText(data));
    QVERIFY(r2.ok);
    QCOMPARE(r2.data.text, data.text);
    QCOMPARE(r2.data.encoding, Encoding::Utf16Le);
}

void TestCore::headingsBasic()
{
    const QString md = QStringLiteral(
        "# 一级\n"
        "正文\n"
        "## 二级 \n"
        "###### 六级\n"
        "####### 七级不是标题\n"
        "#无空格不是标题\n");
    const QVector<Heading> hs = extractHeadings(md);
    QCOMPARE(hs.size(), 3);
    QCOMPARE(hs.at(0).level, 1);
    QCOMPARE(hs.at(0).text, QStringLiteral("一级"));
    QCOMPARE(hs.at(0).line, 0);
    QCOMPARE(hs.at(1).level, 2);
    QCOMPARE(hs.at(1).text, QStringLiteral("二级"));
    QCOMPARE(hs.at(1).line, 2);
    QCOMPARE(hs.at(2).level, 6);
    QCOMPARE(hs.at(2).text, QStringLiteral("六级"));
    QCOMPARE(hs.at(2).line, 3);
}

void TestCore::headingsIgnoreFence()
{
    const QString md = QStringLiteral(
        "```markdown\n"
        "# 代码里的不是标题\n"
        "```\n"
        "# 真标题\n"
        "~~~\n"
        "# 这也是代码\n"
        "~~~\n"
        "## 第二个\n");
    const QVector<Heading> hs = extractHeadings(md);
    QCOMPARE(hs.size(), 2);
    QCOMPARE(hs.at(0).text, QStringLiteral("真标题"));
    QCOMPARE(hs.at(0).line, 3);
    QCOMPARE(hs.at(1).text, QStringLiteral("第二个"));
    QCOMPARE(hs.at(1).line, 7);
}

void TestCore::headingsClosingHashes()
{
    const QString md = QStringLiteral("## 标题 ##\n# C#\n### 末尾多个 ###   \n");
    const QVector<Heading> hs = extractHeadings(md);
    QCOMPARE(hs.size(), 3);
    QCOMPARE(hs.at(0).text, QStringLiteral("标题"));
    QCOMPARE(hs.at(1).text, QStringLiteral("C#"));
    QCOMPARE(hs.at(2).text, QStringLiteral("末尾多个"));
}

void TestCore::statsChineseEnglish()
{
    const Stats s = computeStats(QStringLiteral("你好 world hello_world\n第二行"));
    // 中文：你 好 第 二 行 = 5；英文：world、hello_world = 2
    QCOMPARE(s.words, 7);
    QCOMPARE(s.lines, 2);
    QCOMPARE(s.chars, qint64(QStringLiteral("你好 world hello_world\n第二行").size()));

    const Stats skipped = computeStats(QStringLiteral("abc"), 2);
    QVERIFY(!skipped.wordsComputed);
    QCOMPARE(skipped.lines, 1);
}

void TestCore::renderGfm()
{
    const QString md = QStringLiteral(
        "# 标题\n\n"
        "**粗体** 和 [链接](https://example.com)\n\n"
        "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
        "```cpp\nint x = 1;\n```\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(html.contains(QStringLiteral("<h1>标题</h1>")));
    QVERIFY(html.contains(QStringLiteral("<strong>粗体</strong>")));
    QVERIFY(html.contains(QStringLiteral("href=\"https://example.com\"")));
    QVERIFY(html.contains(QStringLiteral("<table>")));
    QVERIFY(html.contains(QStringLiteral("<td>1</td>")));
    QVERIFY(html.contains(QStringLiteral("<pre><code class=\"language-cpp\">")));
    QVERIFY(html.contains(QStringLiteral("int x = 1;")));
}

void TestCore::renderTaskListAndStrike()
{
    const QString md = QStringLiteral("- [x] 已完成\n- [ ] 未完成\n\n~~删除线~~\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(html.contains(QStringLiteral("&#9745;")));
    QVERIFY(html.contains(QStringLiteral("&#9744;")));
    QVERIFY(!html.contains(QStringLiteral("<input")));
    QVERIFY(html.contains(QStringLiteral("<s>删除线</s>")));
}

void TestCore::renderEscapesHtml()
{
    const QString html = renderMarkdownToHtml(QStringLiteral("a < b & c > d\n"));
    QVERIFY(html.contains(QStringLiteral("a &lt; b &amp; c &gt; d")));
}

void TestCore::renderWikiLinks()
{
    const QString md = QStringLiteral("[[目标笔记]] 与 [[目标笔记#二级标题|别名显示]] 以及 [[folder/note]]\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(!html.contains(QStringLiteral("x-wikilink")));
    QVERIFY(html.contains(QStringLiteral("href=\"qingmo-wiki:%E7%9B%AE%E6%A0%87%E7%AC%94%E8%AE%B0\" class=\"wikilink\">目标笔记</a>")));
    QVERIFY(html.contains(QStringLiteral(">别名显示</a>")));
    QVERIFY(html.contains(QStringLiteral("%23%E4%BA%8C%E7%BA%A7%E6%A0%87%E9%A2%98")));
    // 普通 Markdown 链接不受影响
    QVERIFY(renderMarkdownToHtml(QStringLiteral("[x](https://example.com)")).contains(QStringLiteral("https://example.com")));
}

void TestCore::renderMathSpans()
{
    const QString md = QStringLiteral(
        "行内 $a < b$ 与 $x^2 + y^2 = z^2$。\n\n"
        "$$\nE = mc^2\n$$\n\n"
        "价格 $5 不变。\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(!html.contains(QStringLiteral("x-equation")));
    QVERIFY(html.contains(QStringLiteral("class=\"math-inline\"")));
    QVERIFY(html.contains(QStringLiteral("font-style: italic")));
    QVERIFY(html.contains(QStringLiteral("color: #7c3aed")));
    QVERIFY(html.contains(QStringLiteral("a &lt; b")));
    QVERIFY(!html.contains(QStringLiteral("a < b")));
    QVERIFY(html.contains(QStringLiteral("x^2 + y^2 = z^2")));

    QVERIFY(html.contains(QStringLiteral("class=\"math-display\"")));
    QVERIFY(html.contains(QStringLiteral("align=\"center\"")));
    QVERIFY(html.contains(QStringLiteral("font-size: 1.15em")));
    QVERIFY(html.contains(QStringLiteral("E = mc^2")));
    QVERIFY(!html.contains(QStringLiteral("<p><p class=\"math-display\"")));

    // 价格中的单个美元符号不误判为公式
    QVERIFY(html.contains(QStringLiteral("价格 $5 不变。")));
    const QString priceOnly = renderMarkdownToHtml(QStringLiteral("价格 $5，仅一个美元符号"));
    QVERIFY(!priceOnly.contains(QStringLiteral("math-inline")));
    QVERIFY(priceOnly.contains(QStringLiteral("$5")));
    const QString prices = renderMarkdownToHtml(QStringLiteral("价格 $5 到 $10 不变"));
    QVERIFY(!prices.contains(QStringLiteral("math-inline")));
    QVERIFY(prices.contains(QStringLiteral("$5 到 $10")));

    // 块级公式中的 HTML 字符保持转义
    const QString blockEsc = renderMarkdownToHtml(QStringLiteral("$$a < b$$"));
    QVERIFY(blockEsc.contains(QStringLiteral("class=\"math-display\"")));
    QVERIFY(blockEsc.contains(QStringLiteral("a &lt; b")));
    QVERIFY(!blockEsc.contains(QStringLiteral("<b")));
    QVERIFY(!blockEsc.contains(QStringLiteral("x-equation")));
}

void TestCore::renderHighlight()
{
    const QString md = QStringLiteral(
        "这是 ==高亮== 文本与 ==中文高亮==。\n\n"
        "==跨行\n高亮==\n\n"
        "`==行内代码==` 与\n\n"
        "```cpp\nint x = 1; // ==围栏代码==\n```\n\n"
        "~~~\n==波浪围栏==\n~~~\n\n"
        "a == b 与 a ==== b，以及 ====\n\n"
        "==<script>alert(1)</script>==\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(html.contains(QStringLiteral("<mark>高亮</mark>")));
    QVERIFY(html.contains(QStringLiteral("background-color: #fff3a3")));
    QVERIFY(html.contains(QStringLiteral("<mark>中文高亮</mark>")));
    // 跨行高亮在同一对标记内
    QVERIFY(html.contains(QStringLiteral("<mark>跨行\n高亮</mark>")));
    // 行内代码与围栏代码中的 == 保持原样
    QVERIFY(html.contains(QStringLiteral("<code>==行内代码==</code>")));
    QVERIFY(html.contains(QStringLiteral("==围栏代码==")));
    QVERIFY(html.contains(QStringLiteral("==波浪围栏==")));
    QVERIFY(!html.contains(QStringLiteral("<mark>行内代码</mark>")));
    QVERIFY(!html.contains(QStringLiteral("<mark>围栏代码</mark>")));
    QVERIFY(!html.contains(QStringLiteral("<mark>波浪围栏</mark>")));
    // 不成对 / 连续等号边界不处理
    QVERIFY(html.contains(QStringLiteral("a == b")));
    QVERIFY(html.contains(QStringLiteral("a ==== b")));
    QVERIFY(!html.contains(QStringLiteral("<mark></mark>")));
    QVERIFY(!html.contains(QStringLiteral("<mark> b </mark>")));
    // 高亮内部的 HTML 注入被转义
    QVERIFY(!html.contains(QStringLiteral("<script")));
    QVERIFY(html.contains(QStringLiteral("&lt;script&gt;alert(1)&lt;/script&gt;")));
}

void TestCore::findTaskListLinesAndLinks()
{
    const QString md = QStringLiteral(
        "```md\n"
        "- [ ] 围栏内跳过\n"
        "```\n"
        "- [x] 任务一\n"
        "普通行\n"
        "1. [ ] 有序任务\n"
        "~~~\n"
        "- [x] 围栏内跳过二\n"
        "~~~\n"
        "* [ ] 星号任务\n"
        "+ [x] 加号任务\n");

    const QVector<int> lines = findTaskListLines(md);
    QCOMPARE(lines.size(), 4);
    QCOMPARE(lines.at(0), 3);
    QCOMPARE(lines.at(1), 5);
    QCOMPARE(lines.at(2), 9);
    QCOMPARE(lines.at(3), 10);

    const QVector<int> paren = findTaskListLines(QStringLiteral("1) [ ] 右括号有序任务\n"));
    QCOMPARE(paren.size(), 1);
    QCOMPARE(paren.at(0), 0);
    QVERIFY(findTaskListLines(QStringLiteral("普通文本\n")).isEmpty());

    // 默认渲染保持原有契约
    const QString plain = renderMarkdownToHtml(md);
    QVERIFY(!plain.contains(QStringLiteral("qingmo-task://")));
    QVERIFY(plain.contains(QStringLiteral("<span class=\"task-checked\">&#9745;</span>")));
    QVERIFY(plain.contains(QStringLiteral("&#9744;")));
    QCOMPARE(plain.count(QStringLiteral("&#9745;")) + plain.count(QStringLiteral("&#9744;")),
             lines.size());

    // 可点击复选框：索引按出现顺序对应 findTaskListLines
    RenderOptions options;
    options.linkTaskCheckboxes = true;
    const QString linked = renderMarkdownToHtml(md, options);
    QCOMPARE(linked.count(QStringLiteral("qingmo-task://")), lines.size());
    for (int i = 0; i < lines.size(); ++i) {
        QVERIFY(linked.contains(QStringLiteral("href=\"qingmo-task://%1\"").arg(i)));
    }
    QVERIFY(linked.contains(QStringLiteral(
        "href=\"qingmo-task://0\" style=\"text-decoration:none;\">&#9745;</a>")));
    QVERIFY(linked.contains(QStringLiteral(
        "href=\"qingmo-task://1\" style=\"text-decoration:none;\">&#9744;</a>")));
    QVERIFY(linked.contains(QStringLiteral(
        "href=\"qingmo-task://2\" style=\"text-decoration:none;\">&#9744;</a>")));
    QVERIFY(linked.contains(QStringLiteral(
        "href=\"qingmo-task://3\" style=\"text-decoration:none;\">&#9745;</a>")));
    QVERIFY(!linked.contains(QStringLiteral("qingmo-task://4")));
    QVERIFY(!linked.contains(QStringLiteral("<input")));
    // 围栏代码块内的任务标记不生成链接
    QVERIFY(linked.contains(QStringLiteral("- [ ] 围栏内跳过")));
    QVERIFY(linked.contains(QStringLiteral("- [x] 围栏内跳过二")));
}

void TestCore::renderFootnotesBasic()
{
    const QString md = QStringLiteral(
        "正文[^1] 与[^note]，再次[^1]。\n\n"
        "[^note]: 第二个定义，含 **粗体** 与 [链接](https://example.com)。\n\n"
        "[^1]: 第一个定义\n"
        "    续行内容\n\n"
        "    第二段。\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(html.contains(QStringLiteral(
        "<sup class=\"footnote-ref\"><a href=\"#fn-1\" id=\"fnref-1\" name=\"fnref-1\" class=\"footnote-ref\">1</a></sup>")));
    QVERIFY(html.contains(QStringLiteral(
        "<sup class=\"footnote-ref\"><a href=\"#fn-1\" id=\"fnref-1-2\" name=\"fnref-1-2\" class=\"footnote-ref\">1</a></sup>")));
    QVERIFY(html.contains(QStringLiteral(
        "<sup class=\"footnote-ref\"><a href=\"#fn-2\" id=\"fnref-2\" name=\"fnref-2\" class=\"footnote-ref\">2</a></sup>")));
    QCOMPARE(html.count(QStringLiteral("class=\"footnote-ref\"")), 6);
    QCOMPARE(html.count(QStringLiteral("id=\"fnref-1\"")), 1);
    QCOMPARE(html.count(QStringLiteral("id=\"fnref-1-2\"")), 1);
    QCOMPARE(html.count(QStringLiteral("id=\"fnref-2\"")), 1);

    const int hrPos = html.indexOf(QStringLiteral("<hr>"));
    QVERIFY(hrPos > 0);
    QVERIFY(html.indexOf(QStringLiteral("正文")) < hrPos);
    QVERIFY(html.indexOf(QStringLiteral("<li id=\"fn-1\">")) > hrPos);
    QVERIFY(html.contains(QStringLiteral("<li id=\"fn-1\"><a name=\"fn-1\"></a>")));
    QVERIFY(html.contains(QStringLiteral("第一个定义\n续行内容")));
    QVERIFY(html.contains(QStringLiteral("第二段")));
    QVERIFY(html.contains(QStringLiteral("<li id=\"fn-2\">")));
    QVERIFY(html.contains(QStringLiteral("<strong>粗体</strong>")));
    QVERIFY(html.contains(QStringLiteral("https://example.com")));
    QVERIFY(html.contains(QStringLiteral("href=\"#fnref-1\" class=\"footnote-backref\"")));
    QVERIFY(html.contains(QStringLiteral("href=\"#fnref-2\" class=\"footnote-backref\"")));
    QVERIFY(!html.contains(QStringLiteral("[^1]: 第一个定义")));
    QVERIFY(!html.contains(QStringLiteral("[^note]:")));

    // 定义出现在引用之前同样生效
    const QString before = renderMarkdownToHtml(QStringLiteral("[^a]: 先定义\n\n引用[^a]\n"));
    QVERIFY(before.contains(QStringLiteral("id=\"fnref-1\"")));
    QVERIFY(before.contains(QStringLiteral("先定义")));

    // 默认选项等价
    RenderOptions opts;
    QCOMPARE(renderMarkdownToHtml(md, opts), html);
}

void TestCore::renderFootnotesEdgeCases()
{
    // 未定义引用保持字面量，不生成脚注区
    const QString undef = renderMarkdownToHtml(QStringLiteral("未定义[^missing]。\n"));
    QVERIFY(undef.contains(QStringLiteral("[^missing]")));
    QVERIFY(!undef.contains(QStringLiteral("footnote-ref")));
    QVERIFY(!undef.contains(QStringLiteral("<hr>")));

    // 重复 id 首定义生效，未引用定义不输出
    const QString dup = renderMarkdownToHtml(QStringLiteral(
        "引用[^d] 与[^used]\n\n[^d]: 第一个\n[^d]: 第二个\n[^used]: 已用\n[^unused]: 未用\n"));
    QVERIFY(dup.contains(QStringLiteral("第一个")));
    QVERIFY(!dup.contains(QStringLiteral("第二个")));
    QVERIFY(dup.contains(QStringLiteral("已用")));
    QVERIFY(!dup.contains(QStringLiteral("未用")));
    QVERIFY(dup.contains(QStringLiteral("id=\"fn-1\"")));
    QVERIFY(dup.contains(QStringLiteral("id=\"fn-2\"")));
    QVERIFY(!dup.contains(QStringLiteral("id=\"fn-3\"")));

    // 标签大小写不敏感
    const QString ci = renderMarkdownToHtml(QStringLiteral("引用[^Note]\n\n[^note]: 大小写匹配\n"));
    QVERIFY(ci.contains(QStringLiteral("大小写匹配")));
    QVERIFY(ci.contains(QStringLiteral("id=\"fnref-1\"")));

    // 围栏代码块 / 缩进代码 / 行内代码中不解析
    const QString codeMd = QStringLiteral(
        "```md\n"
        "[^a]\n"
        "[^a]: 围栏定义\n"
        "```\n\n"
        "    缩进[^a]\n"
        "    [^a]: 缩进定义\n\n"
        "行内 `[^a]` 与 `[^a]: 行内定义`\n");
    const QString codeHtml = renderMarkdownToHtml(codeMd);
    QVERIFY(codeHtml.contains(QStringLiteral("[^a]: 围栏定义")));
    QVERIFY(codeHtml.contains(QStringLiteral("缩进[^a]")));
    QVERIFY(codeHtml.contains(QStringLiteral("[^a]: 缩进定义")));
    QVERIFY(codeHtml.contains(QStringLiteral("<code>[^a]</code>")));
    QVERIFY(codeHtml.contains(QStringLiteral("<code>[^a]: 行内定义</code>")));
    QVERIFY(!codeHtml.contains(QStringLiteral("footnote-ref")));
    QVERIFY(!codeHtml.contains(QStringLiteral("id=\"fn-1\"")));

    // wikilink / 数学公式 / 普通链接不受干扰
    const QString mix = renderMarkdownToHtml(QStringLiteral(
        "[[页面|[^a]]] 与 $x[^a]$ 以及 [普通链接](https://example.com) 和 [^a]\n\n[^a]: 注\n"));
    QVERIFY(mix.contains(QStringLiteral(
        "href=\"qingmo-wiki:%E9%A1%B5%E9%9D%A2\" class=\"wikilink\">[^a]</a>")));
    QVERIFY(mix.contains(QStringLiteral("x[^a]</span>")));
    QVERIFY(mix.contains(QStringLiteral("href=\"https://example.com\"")));
    QCOMPARE(mix.count(QStringLiteral("id=\"fnref-1\"")), 1);
    QVERIFY(mix.contains(QStringLiteral("id=\"fn-1\"")));
    QVERIFY(mix.contains(QStringLiteral("注")));

    // 脚注引用后紧跟 ( 时按普通 Markdown 链接处理
    const QString linkLike = renderMarkdownToHtml(QStringLiteral("[^a](https://example.com)\n\n[^a]: 注\n"));
    QVERIFY(linkLike.contains(QStringLiteral("href=\"https://example.com\"")));
    QVERIFY(!linkLike.contains(QStringLiteral("footnote-ref")));
    QVERIFY(!linkLike.contains(QStringLiteral("<hr>")));

    // 转义引用保持字面量
    const QString escapedHtml = renderMarkdownToHtml(QStringLiteral("\\[^a] 与 [^a]\n\n[^a]: 注\n"));
    QVERIFY(escapedHtml.contains(QStringLiteral("[^a] 与 <sup")));
    QCOMPARE(escapedHtml.count(QStringLiteral("id=\"fnref-1\"")), 1);

    // 高亮内的脚注引用可解析
    const QString hlHtml = renderMarkdownToHtml(QStringLiteral("==高亮[^h]==\n\n[^h]: 高亮脚注\n"));
    QVERIFY(hlHtml.contains(QStringLiteral("<mark>高亮<sup class=\"footnote-ref\">")));
    QVERIFY(hlHtml.contains(QStringLiteral("高亮脚注")));

    // 关闭脚注：不生成脚注区，引用与定义按字面量保留
    RenderOptions off;
    off.footnotes = false;
    const QString offHtml = renderMarkdownToHtml(QStringLiteral("正文[^1] 和 `[^1]`\n\n[^1]: 注释文本\n"), off);
    QVERIFY(!offHtml.contains(QStringLiteral("footnote-ref")));
    QVERIFY(!offHtml.contains(QStringLiteral("<div class=\"footnotes\">")));
    QVERIFY(offHtml.contains(QStringLiteral("正文[^1] 和 <code>[^1]</code>")));
    QVERIFY(offHtml.contains(QStringLiteral("[^1]: 注释文本")));

    // 空定义可渲染
    const QString emptyDef = renderMarkdownToHtml(QStringLiteral("空[^e]\n\n[^e]:\n"));
    QVERIFY(emptyDef.contains(QStringLiteral("id=\"fn-1\"")));
    QVERIFY(emptyDef.contains(QStringLiteral("footnote-backref")));
}

void TestCore::renderInlineHtmlStyles()
{
    const QString details = renderMarkdownToHtml(QStringLiteral(
        "<details><summary>展开标题</summary>\n\n内容 **粗体**\n\n</details>\n\n"
        "<details open><summary><b>粗标题</b></summary><ul><li>项</li></ul></details>\n\n"
        "<details><summary>未闭合"));
    QVERIFY(details.contains(QStringLiteral(
        "<div class=\"details\"><div class=\"details-summary\"><strong>▾ 展开标题</strong></div>")));
    QVERIFY(details.contains(QStringLiteral("<strong>粗体</strong>")));
    QVERIFY(details.contains(QStringLiteral(
        "<div class=\"details-summary\"><strong>▾ <b>粗标题</b></strong></div>")));
    QVERIFY(details.contains(QStringLiteral("<li>项</li>")));
    QVERIFY(details.contains(QStringLiteral("<strong>▾ 未闭合")));
    QVERIFY(details.endsWith(QStringLiteral("</strong></div></div>")));
    QVERIFY(!details.contains(QStringLiteral("<details")));
    QVERIFY(!details.contains(QStringLiteral("</details")));
    QVERIFY(!details.contains(QStringLiteral("<summary")));
    QVERIFY(!details.contains(QStringLiteral("</summary")));
    QCOMPARE(details.count(QStringLiteral("<div class=\"details\">")), 3);
    QCOMPARE(details.count(QStringLiteral("</div>")), 6);

    // 未闭合 <mark> 自动补齐
    const QString unclosedMark = renderMarkdownToHtml(QStringLiteral("<mark>未闭合"));
    QVERIFY(unclosedMark.contains(QStringLiteral(
        "<span class=\"mark\" style=\"background-color: #fff3a3; color: inherit;\"><mark>未闭合")));
    QVERIFY(unclosedMark.endsWith(QStringLiteral("</mark></span>")));

    const QString inlineTags = renderMarkdownToHtml(QStringLiteral(
        "按 <kbd>Ctrl</kbd>，<mark>高亮</mark>，<sub>下</sub><sup>上</sup>，"
        "<u>下划</u> <s>删</s> <del>d</del> <strike>st</strike> <ins>插</ins> <tt>宽</tt>，"
        "<center>居中</center>，<br>换行\n\n"
        "<img src=\"pic.png\" alt=\"图\" width=\"10\">\n\n"
        "<table border=\"1\"><tr><th>H</th></tr><tr><td>C</td></tr></table>\n"));
    QVERIFY(inlineTags.contains(QStringLiteral(
        "<span class=\"kbd\" style=\"font-family: monospace; background-color: #eef1f5; color: #1f2937;\"><kbd>Ctrl</kbd></span>")));
    QVERIFY(inlineTags.contains(QStringLiteral(
        "<span class=\"mark\" style=\"background-color: #fff3a3; color: inherit;\"><mark>高亮</mark></span>")));
    QVERIFY(inlineTags.contains(QStringLiteral("<sub>下</sub><sup>上</sup>")));
    QVERIFY(inlineTags.contains(QStringLiteral(
        "<u>下划</u> <s>删</s> <s>d</s> <s>st</s> <u>插</u> <code>宽</code>")));
    QVERIFY(inlineTags.contains(QStringLiteral("<center>居中</center>")));
    QVERIFY(inlineTags.contains(QStringLiteral("<br>换行")));
    QVERIFY(inlineTags.contains(QStringLiteral("<img src=\"pic.png\" alt=\"图\" width=\"10\">")));
    QVERIFY(inlineTags.contains(QStringLiteral("<table border=\"1\">")));
    QVERIFY(inlineTags.contains(QStringLiteral("<th>H</th>")));
    QVERIFY(inlineTags.contains(QStringLiteral("<td>C</td>")));

    // 已有 ==高亮== 不重复包裹
    const QString existing = renderMarkdownToHtml(QStringLiteral("==已有高亮=="));
    QVERIFY(existing.contains(QStringLiteral(
        "<span style=\"background-color: #fff3a3; color: inherit;\"><mark>已有高亮</mark></span>")));
    QVERIFY(!existing.contains(QStringLiteral("class=\"mark\"")));
}

void TestCore::renderHtmlSanitizeAndDegrade()
{
    const QString html = renderMarkdownToHtml(QStringLiteral(
        "<script>alert(1)</script><style>body{color:red}</style>可见<!-- 注释 -->结尾\n\n"
        "<details><summary>标题</summary><script>bad()</script><style>.x{}</style><p>保留内容</p></details>\n\n"
        "<a href=\"javascript:alert(1)\">危险链接</a> <a href=\"https://example.com\" onclick=\"evil()\">安全链接</a>\n\n"
        "<img src=\"javascript:alert(1)\" alt=\"坏图\"> <img alt=\"无源图\"> <img src=\"ok.png\" alt=\"好图\" onerror=\"evil()\">\n\n"
        "<input type=\"checkbox\" checked> <input type=\"checkbox\"> <input type=\"text\">\n\n"
        "<svg width=\"10\"><path d=\"M0 0\"/><text>图内文字</text></svg>\n\n"
        "<page-section style=\"color:blue\">未知块</page-section>\n\n"
        "<span style=\"display:none; position:absolute; width:100px; color:red; font-weight:bold; --x:1; transform:rotate(2deg)\">样式</span>\n\n"
        "<span style=\"background:url(javascript:alert(1)); color:#123456\">安全</span>\n\n"
        "<p style=\"text-align:center; margin-top:4px; background-color:#f0f0f0;\">段</p>\n"));
    QVERIFY(!html.contains(QStringLiteral("<script")));
    QVERIFY(!html.contains(QStringLiteral("alert(1)")));
    QVERIFY(!html.contains(QStringLiteral("bad()")));
    QVERIFY(!html.contains(QStringLiteral("<style")));
    QVERIFY(!html.contains(QStringLiteral(".x{}")));
    QVERIFY(!html.contains(QStringLiteral("注释")));
    QVERIFY(html.contains(QStringLiteral("可见")));
    QVERIFY(html.contains(QStringLiteral("结尾")));
    QVERIFY(html.contains(QStringLiteral("保留内容")));
    QVERIFY(!html.contains(QStringLiteral("onclick")));
    QVERIFY(!html.contains(QStringLiteral("onerror")));
    QVERIFY(!html.contains(QStringLiteral("javascript:")));
    QVERIFY(html.contains(QStringLiteral("危险链接")));
    QVERIFY(html.contains(QStringLiteral("href=\"https://example.com\"")));
    QVERIFY(html.contains(QStringLiteral("安全链接")));
    QVERIFY(html.contains(QStringLiteral("坏图")));
    QVERIFY(html.contains(QStringLiteral("无源图")));
    QVERIFY(html.contains(QStringLiteral("<img src=\"ok.png\" alt=\"好图\">")));
    QVERIFY(!html.contains(QStringLiteral("<input")));
    QVERIFY(html.contains(QStringLiteral("&#9745;")));
    QVERIFY(html.contains(QStringLiteral("&#9744;")));
    QVERIFY(!html.contains(QStringLiteral("<path")));
    QVERIFY(html.contains(QStringLiteral("图内文字")));
    QVERIFY(!html.contains(QStringLiteral("<page-section")));
    QVERIFY(html.contains(QStringLiteral("<span style=\"color:blue\">未知块</span>")));
    QVERIFY(html.contains(QStringLiteral("<span style=\"color:red; font-weight:bold\">样式</span>")));
    QVERIFY(!html.contains(QStringLiteral("display:none")));
    QVERIFY(!html.contains(QStringLiteral("transform")));
    QVERIFY(!html.contains(QStringLiteral("--x")));
    QVERIFY(!html.contains(QStringLiteral("width:100px")));
    QVERIFY(html.contains(QStringLiteral("<span style=\"color:#123456\">安全</span>")));
    QVERIFY(!html.contains(QStringLiteral("background:url")));
    QVERIFY(html.contains(QStringLiteral(
        "<p style=\"text-align:center; margin-top:4px; background-color:#f0f0f0;\">段</p>")));

    // 未闭合 details 仍输出可见内容且标签平衡
    const QString unclosed = renderMarkdownToHtml(QStringLiteral("<details><summary>标题"));
    QVERIFY(unclosed.contains(QStringLiteral("标题")));
    QCOMPARE(unclosed.count(QStringLiteral("<div")), 2);
    QCOMPARE(unclosed.count(QStringLiteral("</div>")), 2);
}

void TestCore::renderFrontMatterOmitted()
{
    const QString md = QStringLiteral(
        "---\n"
        "title: FM_SECRET_TITLE\n"
        "tags: [a, b]\n"
        "---\n\n"
        "# 正文标题\n\n"
        "正文段落。\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(!html.contains(QStringLiteral("FM_SECRET_TITLE")));
    QVERIFY(!html.contains(QStringLiteral("tags:")));
    QVERIFY(!html.contains(QStringLiteral("<hr")));
    QVERIFY(html.contains(QStringLiteral("<h1>正文标题</h1>")));
    QVERIFY(html.contains(QStringLiteral("正文段落")));

    // 以 ... 作为闭合行同样识别
    const QString dots = renderMarkdownToHtml(QStringLiteral(
        "---\ntitle: DOTS_TITLE\n...\n\n# 标题\n"));
    QVERIFY(!dots.contains(QStringLiteral("DOTS_TITLE")));
    QVERIFY(!dots.contains(QStringLiteral("<hr")));
    QVERIFY(dots.contains(QStringLiteral("<h1>标题</h1>")));

    // 空 front matter 整体隐藏
    const QString emptyFm = renderMarkdownToHtml(QStringLiteral("---\n---\n\n段落文本\n"));
    QVERIFY(!emptyFm.contains(QStringLiteral("<hr")));
    QVERIFY(emptyFm.contains(QStringLiteral("段落文本")));

    // CRLF 与 UTF-8 BOM 场景
    const QString crlf = renderMarkdownToHtml(QStringLiteral(
        "﻿---\r\ntitle: CRLF_TITLE\r\n---\r\n\r\n# 标题\r\n"));
    QVERIFY(!crlf.contains(QStringLiteral("CRLF_TITLE")));
    QVERIFY(!crlf.contains(QStringLiteral("<hr")));
    QVERIFY(crlf.contains(QStringLiteral("<h1>标题</h1>")));

    // 未闭合首部 --- 保留为普通分隔线
    const QString unclosed = renderMarkdownToHtml(QStringLiteral("---\n\n# 标题\n\n正文\n"));
    QVERIFY(unclosed.contains(QStringLiteral("<hr")));
    QVERIFY(unclosed.contains(QStringLiteral("<h1>标题</h1>")));
    QVERIFY(unclosed.contains(QStringLiteral("正文")));

    // 非文档开头的分隔线不受影响
    const QString middleHr = renderMarkdownToHtml(QStringLiteral(
        "段落前\n\n---\n\n# 标题\n\n---\n"));
    QVERIFY(middleHr.contains(QStringLiteral("<hr")));
    QVERIFY(middleHr.contains(QStringLiteral("<h1>标题</h1>")));
}

void TestCore::htmlToMarkdownBlocks()
{
    const QString html = QStringLiteral(
        "<h1>标题一</h1><h3>三级</h3>"
        "<p>段落一<br>第二行</p>"
        "<p>普通 <strong>粗体</strong> 与 <em>斜体</em> 与 <del>删除</del> 与 <code>code</code></p>"
        "<p><span style=\"font-weight:bold\">样式粗体</span> 与 <span style=\"font-style: italic\">样式斜体</span></p>"
        "<hr>"
        "<blockquote><p>引用一</p><p>引用二</p></blockquote>"
        "<ul><li>无序一<ul><li>嵌套二</li></ul></li><li>无序三</li></ul>"
        "<ol start=\"3\"><li>有序甲</li><li>有序乙</li></ol>"
        "<p><a href=\"https://example.com\">链接</a> <img src=\"img/a.png\" alt=\"图片\" title=\"标题\"></p>"
        "<pre><code class=\"language-cpp\">int main() {\n  return 0;\n}</code></pre>");
    const QString md = htmlToMarkdown(html);
    QVERIFY(md.contains(QStringLiteral("# 标题一")));
    QVERIFY(md.contains(QStringLiteral("### 三级")));
    QVERIFY(md.contains(QStringLiteral("段落一  \n第二行")));
    QVERIFY(md.contains(QStringLiteral("普通 **粗体** 与 *斜体* 与 ~~删除~~ 与 `code`")));
    QVERIFY(md.contains(QStringLiteral("**样式粗体** 与 *样式斜体*")));
    QVERIFY(md.contains(QStringLiteral("\n---\n")));
    QVERIFY(md.contains(QStringLiteral("> 引用一\n>\n> 引用二")));
    QVERIFY(md.contains(QStringLiteral("- 无序一\n    - 嵌套二\n- 无序三")));
    QVERIFY(md.contains(QStringLiteral("3. 有序甲\n4. 有序乙")));
    QVERIFY(md.contains(QStringLiteral("[链接](https://example.com)")));
    QVERIFY(md.contains(QStringLiteral("![图片](img/a.png \"标题\")")));
    QVERIFY(md.contains(QStringLiteral("```cpp\nint main() {\n  return 0;\n}\n```")));
    QVERIFY(!md.contains(QStringLiteral("<h1")));
    QVERIFY(!md.contains(QStringLiteral("<p>")));
    QVERIFY(!md.contains(QStringLiteral("<ul>")));
    QVERIFY(!md.contains(QStringLiteral("<blockquote")));
    QVERIFY(!md.contains(QStringLiteral("<pre>")));
}

void TestCore::htmlToMarkdownWord()
{
    const QString html = QStringLiteral(
        "<html xmlns:o=\"urn:schemas-microsoft-com:office:office\"><head>"
        "<meta http-equiv=Content-Type content=\"text/html; charset=utf-8\">"
        "<title>嵌入标题</title>"
        "<style>@font-face{font-family:x} p.MsoNormal{mso-style-name:\"Normal\";}</style>"
        "<!--[if gte mso 9]><xml><o:OfficeDocumentSettings><o:AllowPNG/></o:OfficeDocumentSettings></xml><![endif]-->"
        "</head><body lang=ZH-CN style='tab-interval:21.0pt'>"
        "<h1>项目报告</h1>"
        "<p class=MsoNormal style='margin:0cm'><b>重要</b> 结论与 <i>说明</i>，见 "
        "<a href=\"https://example.com/r?a=1&amp;b=2\">报告</a>。<o:p></o:p></p>"
        "<p class=MsoNormal><o:p>&nbsp;</o:p></p>"
        "<p class=MsoNormal>&nbsp;</p>"
        "<p class=MsoNormal>第一行<br>第二行 &amp; &lt;code&gt; &nbsp; &#20013;&#x6587;</p>"
        "<p class=MsoListParagraphCxSpFirst style='margin-left:18.0pt;mso-list:l0 level1 lfo1'>"
        "<![if !supportLists]><span style='font-family:Symbol'><span style='mso-list:Ignore'>·<span>&nbsp;&nbsp;</span></span></span><![endif]>列表项一</p>"
        "<p class=MsoListParagraphCxSpLast style='margin-left:18.0pt;mso-list:l0 level1 lfo1'>"
        "<![if !supportLists]><span style='mso-list:Ignore'>·&nbsp;&nbsp;</span><![endif]>列表项二</p>"
        "<ul><li>项目一<ul><li>子项</li></ul></li><li>项目二</li></ul>"
        "<table class=MsoTableGrid border=1><tr><td width=100>名称</td><td>数值</td></tr>"
        "<tr><td><b>甲</b></td><td>10</td></tr></table>"
        "<p class=MsoNormal><img src=\"file:///C:/tmp/pic.png\" alt=\"示意图\"><o:p></o:p></p>"
        "<div align=center style='text-align:center'>居中段落</div>"
        "</body></html>");
    const QString md = htmlToMarkdown(html);
    QVERIFY(md.contains(QStringLiteral("# 项目报告")));
    QVERIFY(md.contains(QStringLiteral(
        "**重要** 结论与 *说明*，见 [报告](https://example.com/r?a=1&b=2)。")));
    QVERIFY(!md.contains(QStringLiteral("&nbsp;")));
    QVERIFY(!md.contains(QStringLiteral("&amp;")));
    QVERIFY(!md.contains(QStringLiteral("mso-")));
    QVERIFY(!md.contains(QStringLiteral("Mso")));
    QVERIFY(!md.contains(QStringLiteral("class=")));
    QVERIFY(!md.contains(QStringLiteral("style=")));
    QVERIFY(!md.contains(QStringLiteral("<style")));
    QVERIFY(!md.contains(QStringLiteral("<xml")));
    QVERIFY(!md.contains(QStringLiteral("OfficeDocumentSettings")));
    QVERIFY(!md.contains(QStringLiteral("嵌入标题")));
    QVERIFY(!md.contains(QStringLiteral("@font-face")));
    QVERIFY(md.contains(QStringLiteral("第一行  \n第二行 & \\<code> 中文")));
    QVERIFY(md.contains(QStringLiteral("- 列表项一\n- 列表项二")));
    QVERIFY(md.contains(QStringLiteral("- 项目一\n    - 子项\n- 项目二")));
    QVERIFY(md.contains(QStringLiteral(
        "|  |  |\n| --- | --- |\n| 名称 | 数值 |\n| **甲** | 10 |")));
    QVERIFY(md.contains(QStringLiteral("![示意图](file:///C:/tmp/pic.png)")));
    QVERIFY(md.contains(QStringLiteral("居中段落")));
    QVERIFY(!md.contains(QStringLiteral("\n\n\n")));
}

void TestCore::htmlToMarkdownTables()
{
    const QString basic = htmlToMarkdown(QStringLiteral(
        "<table><thead><tr><th>姓名</th><th>分数</th></tr></thead>"
        "<tbody><tr><td>张三</td><td>95</td></tr></tbody></table>"));
    QCOMPARE(basic, QStringLiteral("| 姓名 | 分数 |\n| --- | --- |\n| 张三 | 95 |"));

    const QString noHeader = htmlToMarkdown(QStringLiteral(
        "<table><tr><td>A</td><td>B</td></tr><tr><td>1</td><td>2</td></tr></table>"));
    QCOMPARE(noHeader, QStringLiteral("|  |  |\n| --- | --- |\n| A | B |\n| 1 | 2 |"));

    const QString thRow = htmlToMarkdown(QStringLiteral(
        "<table><tr><th>H1</th><th>H2</th></tr><tr><td>1</td><td>2</td></tr></table>"));
    QCOMPARE(thRow, QStringLiteral("| H1 | H2 |\n| --- | --- |\n| 1 | 2 |"));

    const QString spans = htmlToMarkdown(QStringLiteral(
        "<table><thead><tr><th>A</th><th>B</th><th>C</th></tr></thead><tbody>"
        "<tr><td rowspan=\"2\">跨行</td><td>B1</td><td>C1</td></tr>"
        "<tr><td>B2</td><td>C2</td></tr>"
        "<tr><td colspan=\"2\">跨列</td><td>C3</td></tr></tbody></table>"));
    QCOMPARE(spans, QStringLiteral(
        "| A | B | C |\n| --- | --- | --- |\n"
        "| 跨行 | B1 | C1 |\n|  | B2 | C2 |\n| 跨列 |  | C3 |"));

    const QString cells = htmlToMarkdown(QStringLiteral(
        "<table><tr><th>列</th><th>备注</th></tr>"
        "<tr><td>a<br>b</td><td>x|y</td></tr>"
        "<tr><td><p>段一</p><p>段二</p></td><td><code>a|b</code></td></tr></table>"));
    QVERIFY(cells.contains(QStringLiteral("| a<br>b | x\\|y |")));
    QVERIFY(cells.contains(QStringLiteral("| 段一<br>段二 | `a\\|b` |")));

    const QString excel = htmlToMarkdown(QStringLiteral(
        "<html><head><meta charset=utf-8><style>.xl65{background:#fff}</style>"
        "<!--[if gte mso 9]><xml><x:ExcelWorkbook/></xml><![endif]--></head><body>"
        "<table border=0 cellpadding=0 cellspacing=0><colgroup><col width=64></colgroup>"
        "<tr><td class=xl65>姓名</td><td class=xl66>分数</td></tr>"
        "<tr height=19><td>张三</td><td>95</td></tr>"
        "<tr><td colspan=2>合计</td><td>100</td></tr></table></body></html>"));
    QCOMPARE(excel, QStringLiteral(
        "|  |  |  |\n| --- | --- | --- |\n"
        "| 姓名 | 分数 |  |\n| 张三 | 95 |  |\n| 合计 |  | 100 |"));
    QVERIFY(!excel.contains(QStringLiteral("xl65")));
    QVERIFY(!excel.contains(QStringLiteral("ExcelWorkbook")));

    const QString caption = htmlToMarkdown(QStringLiteral(
        "<table><caption>表题</caption><tr><th>A</th></tr><tr><td>1</td></tr></table>"));
    QCOMPARE(caption, QStringLiteral("表题\n\n| A |\n| --- |\n| 1 |"));

    QCOMPARE(htmlToMarkdown(QStringLiteral("<table><tr><td>&nbsp;</td></tr></table>"),
                            QStringLiteral("空")),
             QStringLiteral("空"));
}

void TestCore::htmlToMarkdownEdgeCases()
{
    QCOMPARE(htmlToMarkdown(QString()), QString());
    QCOMPARE(htmlToMarkdown(QStringLiteral("   \n\t ")), QString());
    QCOMPARE(htmlToMarkdown(QString(), QStringLiteral("纯文本\n第二行")),
             QStringLiteral("纯文本\n第二行"));
    QCOMPARE(htmlToMarkdown(QStringLiteral("  "), QStringLiteral("回退")), QStringLiteral("回退"));
    QCOMPARE(htmlToMarkdown(QStringLiteral("<style>.a{}</style><!-- c -->"), QStringLiteral("回退")),
             QStringLiteral("回退"));
    QCOMPARE(htmlToMarkdown(QStringLiteral("<p>正文</p>"), QStringLiteral("回退")),
             QStringLiteral("正文"));
    QCOMPARE(htmlToMarkdown(QString(), QStringLiteral("a\r\nb\r\n")), QStringLiteral("a\nb"));
    QCOMPARE(htmlToMarkdown(QStringLiteral("纯文本 内容")), QStringLiteral("纯文本 内容"));

    const QString entities = htmlToMarkdown(QStringLiteral(
        "<p>&amp; &lt; &gt; &quot; &nbsp; &#20013;&#x6587; &copy; &mdash;</p>"));
    QVERIFY(entities.contains(QStringLiteral("&")));
    QVERIFY(entities.contains(QStringLiteral("\\<")));
    QVERIFY(entities.contains(QStringLiteral(">")));
    QVERIFY(entities.contains(QStringLiteral("\"")));
    QVERIFY(entities.contains(QStringLiteral("中文")));
    QVERIFY(entities.contains(QStringLiteral("©")));
    QVERIFY(entities.contains(QStringLiteral("—")));
    QVERIFY(!entities.contains(QStringLiteral("&amp;")));
    QVERIFY(!entities.contains(QStringLiteral("&lt;")));
    QVERIFY(!entities.contains(QStringLiteral("&nbsp;")));
    QVERIFY(!entities.contains(QStringLiteral("&#")));
    QVERIFY(!entities.contains(QChar(0x00A0)));

    const QString escaped = htmlToMarkdown(QStringLiteral(
        "<p>*star* [link]</p><p># 不是标题</p><p>- 不是列表</p><p>1. 不是有序</p><p>&gt; 不是引用</p>"));
    QVERIFY(escaped.contains(QStringLiteral("\\*star\\* \\[link\\]")));
    QVERIFY(escaped.contains(QStringLiteral("\\# 不是标题")));
    QVERIFY(escaped.contains(QStringLiteral("\\- 不是列表")));
    QVERIFY(escaped.contains(QStringLiteral("1\\. 不是有序")));
    QVERIFY(escaped.contains(QStringLiteral("\\> 不是引用")));

    const QString tw = htmlToMarkdown(QStringLiteral("<p><b><i>粗斜</i></b></p>"));
    QCOMPARE(tw, QStringLiteral("***粗斜***"));

    HtmlToMarkdownOptions opts;
    opts.preserveImages = false;
    opts.preserveLinks = false;
    opts.escapeMarkdown = false;
    QCOMPARE(htmlToMarkdown(QStringLiteral(
                 "<p><a href=\"https://e.com\">链接</a> <img src=\"x.png\" alt=\"图\"> *星号*</p>"),
                            QString(), opts),
             QStringLiteral("链接 图 *星号*"));
    QCOMPARE(htmlToMarkdown(QStringLiteral(
                 "<p><a href=\"https://e.com\">链接</a> <img src=\"x.png\" alt=\"图\"> *星号*</p>"),
                            opts),
             QStringLiteral("链接 图 *星号*"));

    const QString preTicks = htmlToMarkdown(QStringLiteral(
        "<pre><code>a &lt; b &amp;&amp; c\n```\n</code></pre>"));
    QVERIFY(preTicks.startsWith(QStringLiteral("````\n")));
    QVERIFY(preTicks.contains(QStringLiteral("a < b && c\n```\n")));
    QVERIFY(preTicks.endsWith(QStringLiteral("\n````")));
    QCOMPARE(htmlToMarkdown(QStringLiteral("<p>用 <code>a`b</code></p>")),
             QStringLiteral("用 ``a`b``"));

    const QString malformed = htmlToMarkdown(QStringLiteral(
        "<p><b>未闭合 <i>斜体</p><p>下一段<table><tr><td>格1<td>格2<tr><td>格3</table>"));
    QVERIFY(malformed.contains(QStringLiteral("**未闭合 *斜体***")));
    QVERIFY(malformed.contains(QStringLiteral("下一段")));
    QVERIFY(malformed.contains(QStringLiteral("| 格1 | 格2 |\n| 格3 |  |")));

    QString deepHtml;
    deepHtml.reserve(8000 * 11);
    for (int i = 0; i < 8000; ++i) {
        deepHtml += QStringLiteral("<div>");
    }
    deepHtml += QStringLiteral("深层文本");
    for (int i = 0; i < 8000; ++i) {
        deepHtml += QStringLiteral("</div>");
    }
    const QString deep = htmlToMarkdown(deepHtml);
    QVERIFY(deep.contains(QStringLiteral("深层文本")));
    QVERIFY(deep.size() < 1000);

    QString deepBold;
    for (int i = 0; i < 4000; ++i) {
        deepBold += QStringLiteral("<b>");
    }
    deepBold += QStringLiteral("深层粗体");
    for (int i = 0; i < 4000; ++i) {
        deepBold += QStringLiteral("</b>");
    }
    const QString bold = htmlToMarkdown(deepBold);
    QVERIFY(bold.contains(QStringLiteral("深层粗体")));
    QVERIFY(bold.size() < 2000);
}

void TestCore::renderTocAndAnchors()
{
    const QString md = QStringLiteral(
        "---\n"
        "title: fm-secret\n"
        "---\n\n"
        "# 你好 世界\n\n"
        "[TOC]\n\n"
        "## 你好 世界\n\n"
        "### A & B！\n\n"
        "## C++ 指南\n\n"
        "## 你好 世界\n\n"
        "```md\n"
        "# 代码内伪标题\n"
        "[TOC]\n"
        "```\n\n"
        "<!--\n"
        "# 注释内伪标题\n"
        "-->\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(!html.contains(QStringLiteral("fm-secret")));
    QVERIFY(!html.contains(QStringLiteral("代码内伪标题</a>")));
    QVERIFY(!html.contains(QStringLiteral("<a name=\"代码内伪标题\">")));
    QVERIFY(!html.contains(QStringLiteral("注释内伪标题")));
    // 中文/空格/标点/重名 slug
    QVERIFY(html.contains(QStringLiteral("<h1><a name=\"你好-世界\"></a>你好 世界</h1>")));
    QVERIFY(html.contains(QStringLiteral("<h2><a name=\"你好-世界-1\"></a>你好 世界</h2>")));
    QVERIFY(html.contains(QStringLiteral("<h2><a name=\"你好-世界-2\"></a>你好 世界</h2>")));
    QVERIFY(html.contains(QStringLiteral("<h3><a name=\"a-b\"></a>A &amp; B！</h3>")));
    QVERIFY(html.contains(QStringLiteral("<h2><a name=\"c-指南\"></a>C++ 指南</h2>")));
    // 目录块替换：嵌套列表 + 锚点链接，保留代码块内 [TOC]
    QVERIFY(!html.contains(QStringLiteral("qingmo-toc-marker")));
    QVERIFY(html.contains(QStringLiteral("class=\"qingmo-toc toc\"")));
    QVERIFY(html.contains(QStringLiteral("href=\"#你好-世界\"")));
    QVERIFY(html.contains(QStringLiteral("href=\"#你好-世界-1\"")));
    QVERIFY(html.contains(QStringLiteral("href=\"#a-b\"")));
    QVERIFY(html.count(QStringLiteral("<ul style=\"list-style-type:none")) >= 3);
    QVERIFY(html.contains(QStringLiteral("[TOC]"))); // 围栏代码内保留字面量

    // 无标题时显示占位提示
    const QString empty = renderMarkdownToHtml(QStringLiteral("[toc]\n\n正文段落"));
    QVERIFY(empty.contains(QStringLiteral("暂无标题")));
    QVERIFY(empty.contains(QStringLiteral("正文段落")));
    QVERIFY(!empty.contains(QStringLiteral("qingmo-toc toc")));

    // 无 [TOC] 且无内部链接时保持既有标题输出契约；有内部 # 链接时注入唯一锚点
    const QString noToc = renderMarkdownToHtml(QStringLiteral("# 标题\n\n## 标题\n"));
    QVERIFY(noToc.contains(QStringLiteral("<h1>标题</h1>")));
    QVERIFY(noToc.contains(QStringLiteral("<h2>标题</h2>")));
    QVERIFY(!noToc.contains(QStringLiteral("qingmo-toc")));
    const QString innerLink = renderMarkdownToHtml(QStringLiteral("# 标题\n\n## 标题\n\n[跳转](#标题-1)\n"));
    QVERIFY(innerLink.contains(QStringLiteral("<h1><a name=\"标题\"></a>标题</h1>")));
    QVERIFY(innerLink.contains(QStringLiteral("<h2><a name=\"标题-1\"></a>标题</h2>")));
    QVERIFY(innerLink.contains(QStringLiteral("href=\"#%E6%A0%87%E9%A2%98-1\"")));
}

void TestCore::renderCallouts()
{
    const QString md = QStringLiteral(
        "> [!NOTE] 自定义标题\n"
        "> 正文 **加粗** 与 [链接](https://example.com)\n"
        ">\n"
        "> - 项目一\n"
        "> - 项目二\n\n"
        "> [!tip]\n"
        "> 小写提示\n\n"
        "> [!IMPORTANT]\n"
        "> 重要内容\n\n"
        "> [!WARNING]\n"
        "> 警告内容\n\n"
        "> [!CAUTION]\n"
        "> 危险内容\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(html.contains(QStringLiteral("class=\"callout callout-note\"")));
    QVERIFY(html.contains(QStringLiteral("border-left:4px solid #0969da")));
    QVERIFY(html.contains(QStringLiteral("background-color:#ddf4ff")));
    QVERIFY(html.contains(QStringLiteral("自定义标题")));
    QVERIFY(html.contains(QStringLiteral("<strong>加粗</strong>")));
    QVERIFY(html.contains(QStringLiteral("<a href=\"https://example.com\">链接</a>")));
    QVERIFY(html.contains(QStringLiteral("<li>项目一</li>")));
    QVERIFY(html.contains(QStringLiteral("class=\"callout callout-tip\"")));
    QVERIFY(html.contains(QStringLiteral("border-left:4px solid #1a7f37")));
    QVERIFY(html.contains(QStringLiteral("background-color:#dafbe1")));
    QVERIFY(html.contains(QStringLiteral("class=\"callout callout-important\"")));
    QVERIFY(html.contains(QStringLiteral("border-left:4px solid #8250df")));
    QVERIFY(html.contains(QStringLiteral("background-color:#fbefff")));
    QVERIFY(html.contains(QStringLiteral("class=\"callout callout-warning\"")));
    QVERIFY(html.contains(QStringLiteral("border-left:4px solid #9a6700")));
    QVERIFY(html.contains(QStringLiteral("background-color:#fff8c5")));
    QVERIFY(html.contains(QStringLiteral("class=\"callout callout-caution\"")));
    QVERIFY(html.contains(QStringLiteral("border-left:4px solid #cf222e")));
    QVERIFY(html.contains(QStringLiteral("background-color:#ffebe9")));
    QVERIFY(html.contains(QStringLiteral("小写提示")));

    // 暗色调色板
    RenderOptions dark;
    dark.darkTheme = true;
    const QString darkHtml = renderMarkdownToHtml(md, dark);
    QVERIFY(darkHtml.contains(QStringLiteral("border-left:4px solid #58a6ff")));
    QVERIFY(darkHtml.contains(QStringLiteral("background-color:#13283d")));
    QVERIFY(darkHtml.contains(QStringLiteral("border-left:4px solid #3fb950")));
    QVERIFY(darkHtml.contains(QStringLiteral("border-left:4px solid #a371f7")));
    QVERIFY(darkHtml.contains(QStringLiteral("border-left:4px solid #d29922")));
    QVERIFY(darkHtml.contains(QStringLiteral("border-left:4px solid #f85149")));
    QVERIFY(!darkHtml.contains(QStringLiteral("background-color:#ddf4ff")));

    // 围栏代码/行内代码/普通文本不触发
    const QString skipMd = QStringLiteral(
        "```md\n> [!NOTE] 围栏内伪提示\n```\n\n"
        "`> [!NOTE] 行内伪提示`\n\n"
        "普通 > [!NOTE] 文本\n");
    const QString skipHtml = renderMarkdownToHtml(skipMd);
    QVERIFY(!skipHtml.contains(QStringLiteral("callout-note")));
    QVERIFY(skipHtml.contains(QStringLiteral("围栏内伪提示")));
    QVERIFY(skipHtml.contains(QStringLiteral("行内伪提示")));

    // 嵌套 callout / 内容含表格：降级为无嵌套表格卡片
    const QString nested = renderMarkdownToHtml(QStringLiteral(
        "> [!NOTE] 外层\n"
        "> > [!TIP] 内层\n"
        "> > 内层内容\n\n"
        "> [!WARNING] 带表\n"
        "> | A | B |\n"
        "> | - | - |\n"
        "> | 1 | 2 |\n"));
    QVERIFY(nested.contains(QStringLiteral("callout-note callout-fallback")));
    QVERIFY(nested.contains(QStringLiteral("callout-warning callout-fallback")));
    QVERIFY(nested.contains(QStringLiteral("callout-tip")));
    QVERIFY(nested.contains(QStringLiteral("外层")));
    QVERIFY(nested.contains(QStringLiteral("内层内容")));
    QVERIFY(nested.contains(QStringLiteral("<td>1</td>")));

    // 普通引用块保持原样
    const QString quote = renderMarkdownToHtml(QStringLiteral("> 普通引用\n"));
    QVERIFY(quote.contains(QStringLiteral("<blockquote>")));
    QVERIFY(!quote.contains(QStringLiteral("callout")));
}

void TestCore::renderImageSizeSyntax()
{
    const QString md = QStringLiteral(
        "![图](assets/a.png =300x200)\n\n"
        "![宽](b.png =300x)\n\n"
        "![高](c.png =x200)\n\n"
        "![紧](d.png=400x100)\n\n"
        "![带标题](e.png =120x80 \"说明\")\n\n"
        "![普通](f.png?w=300&h=200)\n\n"
        "[链接](guide.png=300x200)\n\n"
        "![空格](<my pic.png> =90x60)\n\n"
        "![零](z.png =0x200)\n\n"
        "```md\n"
        "![代码](x.png =300x200)\n"
        "```\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(!html.contains(QStringLiteral("qingmo-size")));
    static const QRegularExpression imgRe(QStringLiteral("<img\\b[^>]*>"));
    auto findImg = [&html](const QString& needle) -> QString {
        QRegularExpressionMatchIterator it = imgRe.globalMatch(html);
        while (it.hasNext()) {
            const QString tag = it.next().captured(0);
            if (tag.contains(needle)) {
                return tag;
            }
        }
        return QString();
    };
    const QString imgA = findImg(QStringLiteral("assets/a.png"));
    QVERIFY(!imgA.isEmpty());
    QVERIFY(imgA.contains(QStringLiteral("width=\"300\"")));
    QVERIFY(imgA.contains(QStringLiteral("height=\"200\"")));
    const QString imgB = findImg(QStringLiteral("src=\"b.png\""));
    QVERIFY(!imgB.isEmpty());
    QVERIFY(imgB.contains(QStringLiteral("width=\"300\"")));
    QVERIFY(!imgB.contains(QStringLiteral("height=")));
    const QString imgC = findImg(QStringLiteral("src=\"c.png\""));
    QVERIFY(!imgC.isEmpty());
    QVERIFY(imgC.contains(QStringLiteral("height=\"200\"")));
    QVERIFY(!imgC.contains(QStringLiteral("width=")));
    const QString imgD = findImg(QStringLiteral("src=\"d.png\""));
    QVERIFY(!imgD.isEmpty());
    QVERIFY(imgD.contains(QStringLiteral("width=\"400\"")));
    QVERIFY(imgD.contains(QStringLiteral("height=\"100\"")));
    const QString imgE = findImg(QStringLiteral("src=\"e.png\""));
    QVERIFY(!imgE.isEmpty());
    QVERIFY(imgE.contains(QStringLiteral("title=\"说明\"")));
    QVERIFY(imgE.contains(QStringLiteral("width=\"120\"")));
    QVERIFY(imgE.contains(QStringLiteral("height=\"80\"")));
    const QString imgF = findImg(QStringLiteral("f.png?w=300"));
    QVERIFY(!imgF.isEmpty());
    QVERIFY(!imgF.contains(QStringLiteral("width=")));
    QVERIFY(!imgF.contains(QStringLiteral("height=")));
    // 普通链接不受影响，仍保留 =300x200
    QVERIFY(html.contains(QStringLiteral("href=\"guide.png=300x200\"")));
    // 带空格尖括号路径仍识别尺寸
    const QString imgSpace = findImg(QStringLiteral("my%20pic.png"));
    const QString imgSpaceAlt = imgSpace.isEmpty() ? findImg(QStringLiteral("my pic.png")) : imgSpace;
    QVERIFY(!imgSpaceAlt.isEmpty());
    QVERIFY(imgSpaceAlt.contains(QStringLiteral("width=\"90\"")));
    QVERIFY(imgSpaceAlt.contains(QStringLiteral("height=\"60\"")));
    // 非法尺寸不加属性；围栏代码内保持原样
    QVERIFY(!html.contains(QStringLiteral("width=\"0\"")));
    QVERIFY(html.contains(QStringLiteral("![代码](x.png =300x200)")));
}

void TestCore::renderCodeHighlight()
{
    const QString md = QStringLiteral(
        "```cpp\n"
        "// 注释\n"
        "int x = 42;\n"
        "const char* s = \"hi<>&\";\n"
        "```\n");
    const QString html = renderMarkdownToHtml(md);
    QVERIFY(html.contains(QStringLiteral("<pre><code class=\"language-cpp\">")));
    QVERIFY(html.contains(QStringLiteral("color:#cf222e;\">int</span>")));
    QVERIFY(html.contains(QStringLiteral("color:#57606a;\">// 注释</span>")));
    QVERIFY(html.contains(QStringLiteral("color:#0550ae;\">42</span>")));
    QVERIFY(html.contains(QStringLiteral("color:#0a3069;\">&quot;hi&lt;&gt;&amp;&quot;</span>")));
    QVERIFY(!html.contains(QStringLiteral("<script")));

    // 未知语言 / Mermaid 保持纯文本，不生成颜色 span
    const QString unknown = renderMarkdownToHtml(QStringLiteral("```unknownlang\nint x = 1;\n```\n"));
    QVERIFY(!unknown.contains(QStringLiteral("<span style=\"color:")));
    QVERIFY(unknown.contains(QStringLiteral("int x = 1;")));
    const QString mermaid = renderMarkdownToHtml(QStringLiteral("```mermaid\nflowchart LR\n  A --> B\n```\n"));
    QVERIFY(mermaid.contains(QStringLiteral("language-mermaid")));
    QVERIFY(!mermaid.contains(QStringLiteral("<span style=\"color:")));

    // 暗色调色板
    RenderOptions dark;
    dark.darkTheme = true;
    const QString darkHtml = renderMarkdownToHtml(md, dark);
    QVERIFY(darkHtml.contains(QStringLiteral("color:#ff7b72;\">int</span>")));
    QVERIFY(darkHtml.contains(QStringLiteral("color:#8b949e;\">// 注释</span>")));
    QVERIFY(!darkHtml.contains(QStringLiteral("color:#cf222e;\">int</span>")));

    // 多语言与语言别名
    QVERIFY(isSyntaxHighlightLanguageSupported(QStringLiteral("CPP")));
    QVERIFY(isSyntaxHighlightLanguageSupported(QStringLiteral("ts")));
    QVERIFY(isSyntaxHighlightLanguageSupported(QStringLiteral("yml")));
    QVERIFY(!isSyntaxHighlightLanguageSupported(QStringLiteral("unknownlang")));
    QCOMPARE(normalizeSyntaxHighlightLanguage(QStringLiteral("py")), QStringLiteral("python"));
    const QString py = highlightCodeToHtml(QStringLiteral("def foo():\n    # 注释\n    return 42\n"),
                                           QStringLiteral("python"), false);
    QVERIFY(py.contains(QStringLiteral("color:#cf222e;\">def</span>")));
    QVERIFY(py.contains(QStringLiteral("color:#8250df;\">foo</span>")));
    QVERIFY(py.contains(QStringLiteral("color:#57606a;\"># 注释</span>")));
    QVERIFY(py.contains(QStringLiteral("color:#0550ae;\">42</span>")));
    const QString js = highlightCodeToHtml(QStringLiteral("const x = \"hi\"; function run() { return true; }\n"),
                                           QStringLiteral("js"), false);
    QVERIFY(js.contains(QStringLiteral("color:#cf222e;\">const</span>")));
    QVERIFY(js.contains(QStringLiteral("color:#8250df;\">run</span>")));
    QVERIFY(js.contains(QStringLiteral("color:#0550ae;\">true</span>")));
    const QString json = highlightCodeToHtml(QStringLiteral("{\"key\": 12, \"ok\": true}\n"),
                                             QStringLiteral("json"), false);
    QVERIFY(json.contains(QStringLiteral("color:#0550ae;\">&quot;key&quot;</span>")));
    QVERIFY(json.contains(QStringLiteral("color:#0550ae;\">12</span>")));
    const QString markup = highlightCodeToHtml(QStringLiteral("<div class=\"x\">hi &amp; bye</div>\n"),
                                               QStringLiteral("html"), false);
    QVERIFY(markup.contains(QStringLiteral("color:#116329;\">div</span>")));
    QVERIFY(markup.contains(QStringLiteral("color:#0550ae;\">class</span>")));
    QVERIFY(markup.contains(QStringLiteral("color:#0a3069;\">&quot;x&quot;</span>")));
    const QString bash = highlightCodeToHtml(QStringLiteral("if [ -f $FILE ]; then echo 1; fi # c\n"),
                                             QStringLiteral("bash"), false);
    QVERIFY(bash.contains(QStringLiteral("color:#cf222e;\">if</span>")));
    QVERIFY(bash.contains(QStringLiteral("color:#953800;\">$FILE</span>")));
    const QString sql = highlightCodeToHtml(QStringLiteral("SELECT id FROM users WHERE age > 18 -- hi\n"),
                                            QStringLiteral("sql"), false);
    QVERIFY(sql.contains(QStringLiteral("color:#cf222e;\">SELECT</span>")));
    QVERIFY(sql.contains(QStringLiteral("color:#0550ae;\">18</span>")));
    const QString yaml = highlightCodeToHtml(QStringLiteral("name: demo\nenabled: true\ncount: 42\n# 注释\n"),
                                             QStringLiteral("yaml"), false);
    QVERIFY(yaml.contains(QStringLiteral("color:#0550ae;\">name</span>")));
    QVERIFY(yaml.contains(QStringLiteral("color:#0550ae;\">true</span>")));
    QVERIFY(yaml.contains(QStringLiteral("color:#0550ae;\">42</span>")));
    QVERIFY(yaml.contains(QStringLiteral("color:#57606a;\"># 注释</span>")));
    const QString css = highlightCodeToHtml(QStringLiteral("body { color: #ff0000; margin: 10px; }\n"),
                                            QStringLiteral("css"), false);
    QVERIFY(css.contains(QStringLiteral("color:#116329;\">body</span>")));
    QVERIFY(css.contains(QStringLiteral("color:#0550ae;\">color</span>")));
    QVERIFY(css.contains(QStringLiteral("color:#0550ae;\">#ff0000</span>")));
    QVERIFY(css.contains(QStringLiteral("color:#0550ae;\">10px</span>")));

    // 转义安全且文本可无损还原
    const QString tricky = QStringLiteral("if (a < b && c > d) { s = \"x\"; } // <tag>\n");
    const QString highlighted = highlightCodeToHtml(tricky, QStringLiteral("cpp"), false);
    QVERIFY(!highlighted.contains(QStringLiteral("<tag>")));
    QVERIFY(highlighted.contains(QStringLiteral("&lt;tag&gt;")));
    QString stripped = highlighted;
    stripped.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
    stripped.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    stripped.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    stripped.replace(QStringLiteral("&#x27;"), QStringLiteral("'"));
    stripped.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    stripped.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    stripped.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    QCOMPARE(stripped, tricky);

    // 超大代码块跳过高亮
    const QString big = QStringLiteral("int x = 1;\n").repeated(2100);
    QVERIFY(!isWithinSyntaxHighlightLimits(big));
    QVERIFY(!highlightCodeToHtml(big, QStringLiteral("cpp"), false).contains(QStringLiteral("<span")));
    const QString wide = QStringLiteral("a").repeated(205 * 1024);
    QVERIFY(!isWithinSyntaxHighlightLimits(wide));
}

QTEST_APPLESS_MAIN(TestCore)
#include "test_core.moc"
