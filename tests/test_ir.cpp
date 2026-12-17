// QingMo - IR 顶层源块模型单元测试（纯 QtCore）
#include "editor/sourceblockmodel.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QtTest>

using namespace qingmo;

namespace {

/** 测试侧独立的逻辑行切分（用于核对不变量）。 */
struct LogicalLine {
    int start = 0;
    int end = 0;
};

QVector<LogicalLine> testLines(const QString& md)
{
    QVector<LogicalLine> lines;
    int pos = 0;
    bool first = true;
    while (pos < md.size()) {
        int start = pos;
        if (first && md.at(start) == QChar(0xFEFF)) {
            ++start;
        }
        int end = pos;
        while (end < md.size() && md.at(end) != QLatin1Char('\n')
               && md.at(end) != QLatin1Char('\r')) {
            ++end;
        }
        lines.append({start, end});
        first = false;
        int next = end;
        if (next < md.size()) {
            if (md.at(next) == QLatin1Char('\r') && next + 1 < md.size()
                && md.at(next + 1) == QLatin1Char('\n')) {
                next += 2;
            } else {
                next += 1;
            }
        }
        pos = next;
    }
    return lines;
}

QString kindListString(const QVector<SourceBlock>& blocks)
{
    QStringList names;
    for (const SourceBlock& block : blocks) {
        names << sourceBlockKindLabel(block.kind);
    }
    return names.join(QLatin1Char(','));
}

/** 核对 SourceBlockModel 的全部核心不变量。 */
void verifyInvariants(const QString& md, const BlockParseResult& result)
{
    const QVector<SourceBlock>& blocks = result.blocks;
    const QVector<LogicalLine> lines = testLines(md);
    int prevEnd = 0;
    int prevEndLine = -1;
    for (int i = 0; i < blocks.size(); ++i) {
        const SourceBlock& block = blocks.at(i);
        QCOMPARE(block.index, i);
        QVERIFY2(block.startOffset >= 0, "startOffset 不得为负");
        QVERIFY2(block.endOffset > block.startOffset, "非空块 endOffset 必须大于 startOffset");
        QVERIFY2(block.endOffset <= md.size(), "endOffset 越界");
        QVERIFY2(block.startLine >= 0, "startLine 不得为负");
        QVERIFY2(block.endLine >= block.startLine, "endLine 不得小于 startLine");
        QVERIFY2(block.endLine < lines.size(), "endLine 超出逻辑行数");
        if (i == 0) {
            QVERIFY2(block.startOffset >= 0, "首块偏移非法");
        } else {
            QVERIFY2(block.startOffset > prevEnd, "块必须有序且不重叠");
            QVERIFY2(block.startLine > prevEndLine, "行区间必须有序且不重叠");
        }
        const QString slice = block.slice(md);
        QCOMPARE(slice, md.mid(block.startOffset, block.endOffset - block.startOffset));
        QVERIFY2(!slice.isEmpty(), "块切片不得为空");
        QVERIFY2(!slice.endsWith(QLatin1Char('\n')), "块切片不得含尾部 LF");
        QVERIFY2(!slice.endsWith(QLatin1Char('\r')), "块切片不得含尾部 CR");

        const LogicalLine& firstLine = lines.at(block.startLine);
        const LogicalLine& lastLine = lines.at(block.endLine);
        const QString firstText = md.mid(firstLine.start, firstLine.end - firstLine.start);
        const QString lastText = md.mid(lastLine.start, lastLine.end - lastLine.start);
        QVERIFY2(!firstText.trimmed().isEmpty(), "块首行必须为非空行");
        QVERIFY2(!lastText.trimmed().isEmpty(), "块末行必须为非空行");

        int firstBreak = -1;
        for (int p = 0; p < slice.size(); ++p) {
            if (slice.at(p) == QLatin1Char('\n') || slice.at(p) == QLatin1Char('\r')) {
                firstBreak = p;
                break;
            }
        }
        const QString sliceFirst = firstBreak < 0 ? slice : slice.left(firstBreak);
        int lastBreak = -1;
        for (int p = slice.size() - 1; p >= 0; --p) {
            if (slice.at(p) == QLatin1Char('\n') || slice.at(p) == QLatin1Char('\r')) {
                lastBreak = p;
                break;
            }
        }
        const QString sliceLast = lastBreak < 0 ? slice : slice.mid(lastBreak + 1);
        QVERIFY2(!sliceFirst.trimmed().isEmpty(), "切片首行不得为空");
        QVERIFY2(!sliceLast.trimmed().isEmpty(), "切片末行不得为空");

        prevEnd = block.endOffset;
        prevEndLine = block.endLine;
    }

    // 块 + 间隔空白逐字符还原原文。
    QString rebuilt;
    rebuilt.reserve(md.size());
    int cursor = 0;
    for (const SourceBlock& block : blocks) {
        QVERIFY(block.startOffset >= cursor);
        rebuilt += md.mid(cursor, block.startOffset - cursor);
        rebuilt += block.slice(md);
        cursor = block.endOffset;
    }
    rebuilt += md.mid(cursor);
    QCOMPARE(rebuilt, md);

    // 所有非空行恰好归属一个块，且与二分查找一致。
    for (int line = 0; line < lines.size(); ++line) {
        const LogicalLine& l = lines.at(line);
        const QString text = md.mid(l.start, l.end - l.start);
        if (text.trimmed().isEmpty()) {
            continue;
        }
        const SourceBlock* found = blockAtLine(result, line);
        QVERIFY2(found != nullptr,
                 qPrintable(QStringLiteral("非空行 %1 未被块覆盖: %2").arg(line).arg(text)));
        QVERIFY(found->containsLine(line));
        int linear = -1;
        for (int i = 0; i < blocks.size(); ++i) {
            if (blocks.at(i).containsLine(line)) {
                linear = i;
                break;
            }
        }
        QCOMPARE(linear, found->index);
    }

    // 块内每行（含内部空行）都能通过 blockAtLine 命中同一块。
    for (const SourceBlock& block : blocks) {
        for (int line = block.startLine; line <= block.endLine; ++line) {
            const SourceBlock* hit = blockAtLine(result, line);
            QVERIFY(hit != nullptr);
            QCOMPARE(hit->index, block.index);
        }
        // 起点与末字符偏移必须命中。
        if (block.endOffset > block.startOffset) {
            const SourceBlock* atStart = blockAtOffset(result, block.startOffset);
            const SourceBlock* atLast = blockAtOffset(result, block.endOffset - 1);
            QVERIFY(atStart != nullptr);
            QVERIFY(atLast != nullptr);
            QCOMPARE(atStart->index, block.index);
            QCOMPARE(atLast->index, block.index);
            QVERIFY(blockAtOffset(result, block.endOffset) == nullptr);
        }
    }
    if (!blocks.isEmpty()) {
        QVERIFY(blockAtOffset(result, -1) == nullptr);
        QVERIFY(blockAtOffset(result, md.size()) == nullptr);
        QVERIFY(blockAtLine(result, -1) == nullptr);
        QVERIFY(blockAtLine(result, lines.size()) == nullptr);
    }
}

const SourceBlock* requireBlock(const BlockParseResult& result, int index)
{
    if (index < 0 || index >= result.blocks.size()) {
        return nullptr;
    }
    return &result.blocks.at(index);
}

} // namespace

class TestIr : public QObject
{
    Q_OBJECT

private slots:
    void emptyAndWhitespaceDocuments();
    void frontMatterOnlyAtStart();
    void atxAndSetextHeadings();
    void thematicBreakVsSetext();
    void fencedCodeBlocks();
    void mathBlocks();
    void gfmTables();
    void listsAndContinuations();
    void blockQuotes();
    void paragraphsAndInterrupts();
    void linkRefDefinitions();
    void footnoteDefinitionsAndGroups();
    void htmlBlocksAndUnsupported();
    void indentedCodeIsOther();
    void mixedDocumentKindsAndInvariants();
    void offsetsAndGaps();
    void replaceBlockMinimalAndBounds();
    void blockLookups();
    void bomHandling();
    void crlfAndMixedLineEndings();
    void unicodeAndEmojiOffsets();
    void kindSupportAndLabels();
    void randomizedInvariantSamples();
    void largeDocumentPerformance();
};

void TestIr::emptyAndWhitespaceDocuments()
{
    const QStringList docs{
        QString(),
        QStringLiteral("   \n\t\n\r\n"),
        QStringLiteral("\n\n\n"),
        QString(QChar(0xFEFF)),
        QString(QChar(0xFEFF)) + QStringLiteral("  \n\t"),
    };
    for (const QString& md : docs) {
        const BlockParseResult result = parseBlocks(md);
        QVERIFY(result.blocks.isEmpty());
        QVERIFY(result.complete);
        QVERIFY(result.warning.isEmpty());
        verifyInvariants(md, result);

        SourceBlockModel model(md);
        QCOMPARE(model.blockCount(), 0);
        QVERIFY(model.isComplete());
        QVERIFY(model.blockAtLine(0) == nullptr);
        QVERIFY(model.blockAtOffset(0) == nullptr);
        QVERIFY(model.blockText(0).isEmpty());
    }
}

void TestIr::frontMatterOnlyAtStart()
{
    const QString md = QStringLiteral(
        "---\n"
        "title: 测试\n"
        "tags: [a, b]\n"
        "---\n"
        "\n"
        "# 标题\n"
        "正文\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(result.blocks.size(), 3);
    QCOMPARE(kindListString(result.blocks), QStringLiteral("Front Matter,标题,段落"));
    QVERIFY(result.complete);
    QVERIFY(result.warning.isEmpty());
    QCOMPARE(result.blocks.at(0).startLine, 0);
    QCOMPARE(result.blocks.at(0).endLine, 3);
    QCOMPARE(result.blocks.at(0).slice(md),
             QStringLiteral("---\ntitle: 测试\ntags: [a, b]\n---"));
    QCOMPARE(result.blocks.at(1).startLine, 5);
    QCOMPARE(result.blocks.at(1).slice(md), QStringLiteral("# 标题"));
    QCOMPARE(result.blocks.at(2).slice(md), QStringLiteral("正文"));
    verifyInvariants(md, result);

    // 省略号闭合与内部任意内容（不解析块）。
    const QString dotClose = QStringLiteral(
        "---\n"
        "a: 1\n"
        "\n"
        "# 不是标题\n"
        "...\n"
        "body\n");
    const BlockParseResult dotResult = parseBlocks(dotClose);
    QCOMPARE(dotResult.blocks.size(), 2);
    QCOMPARE(static_cast<int>(dotResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::FrontMatter));
    QCOMPARE(dotResult.blocks.at(0).endLine, 4);
    QCOMPARE(dotResult.blocks.at(1).slice(dotClose), QStringLiteral("body"));
    QVERIFY(dotResult.complete);
    verifyInvariants(dotClose, dotResult);

    // 空 front matter。
    const QString emptyFm = QStringLiteral("---\n---\n\n段落\n");
    const BlockParseResult emptyResult = parseBlocks(emptyFm);
    QCOMPARE(emptyResult.blocks.size(), 2);
    QCOMPARE(static_cast<int>(emptyResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::FrontMatter));
    QCOMPARE(emptyResult.blocks.at(0).slice(emptyFm), QStringLiteral("---\n---"));
    verifyInvariants(emptyFm, emptyResult);

    // 非文件开头不得识别为 front matter。
    const QString later = QStringLiteral("\n---\ntitle: x\n---\n");
    const BlockParseResult laterResult = parseBlocks(later);
    for (const SourceBlock& block : laterResult.blocks) {
        QVERIFY(block.kind != SourceBlockKind::FrontMatter);
    }
    // 首行空行后 --- 是分隔线，title: x + --- 是 Setext 标题。
    QCOMPARE(kindListString(laterResult.blocks), QStringLiteral("分隔线,标题"));
    verifyInvariants(later, laterResult);

    // 未闭合 --- 不视为 front matter。
    const QString unclosed = QStringLiteral("---\ntitle: x\n");
    const BlockParseResult unclosedResult = parseBlocks(unclosed);
    QVERIFY(unclosedResult.blocks.size() >= 1);
    QVERIFY(unclosedResult.blocks.at(0).kind != SourceBlockKind::FrontMatter);
    verifyInvariants(unclosed, unclosedResult);
}

void TestIr::atxAndSetextHeadings()
{
    const QString atx = QStringLiteral(
        "# H1\n"
        "## H2 ##\n"
        "###### 六级   \n");
    const BlockParseResult atxResult = parseBlocks(atx);
    QCOMPARE(atxResult.blocks.size(), 3);
    for (const SourceBlock& block : atxResult.blocks) {
        QCOMPARE(static_cast<int>(block.kind), static_cast<int>(SourceBlockKind::Heading));
    }
    QCOMPARE(atxResult.blocks.at(0).slice(atx), QStringLiteral("# H1"));
    QCOMPARE(atxResult.blocks.at(1).slice(atx), QStringLiteral("## H2 ##"));
    QCOMPARE(atxResult.blocks.at(2).slice(atx), QStringLiteral("###### 六级   "));
    QVERIFY(atxResult.complete);
    verifyInvariants(atx, atxResult);

    const QString notHeading = QStringLiteral(
        "####### 七级不是标题\n"
        "#无空格不是标题\n");
    const BlockParseResult notResult = parseBlocks(notHeading);
    QCOMPARE(notResult.blocks.size(), 1);
    QCOMPARE(static_cast<int>(notResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::Paragraph));
    QCOMPARE(notResult.blocks.at(0).startLine, 0);
    QCOMPARE(notResult.blocks.at(0).endLine, 1);
    verifyInvariants(notHeading, notResult);

    const QString indented = QStringLiteral("  ### 两空格标题\n   ###### 三空格标题\n");
    const BlockParseResult indentedResult = parseBlocks(indented);
    QCOMPARE(indentedResult.blocks.size(), 2);
    for (const SourceBlock& block : indentedResult.blocks) {
        QCOMPARE(static_cast<int>(block.kind), static_cast<int>(SourceBlockKind::Heading));
    }
    verifyInvariants(indented, indentedResult);

    const QString setext = QStringLiteral(
        "标题一\n"
        "=====\n"
        "\n"
        "标题二\n"
        "---\n"
        "\n"
        "多行\n"
        "标题\n"
        "===\n");
    const BlockParseResult setextResult = parseBlocks(setext);
    QCOMPARE(setextResult.blocks.size(), 3);
    QCOMPARE(kindListString(setextResult.blocks), QStringLiteral("标题,标题,标题"));
    QCOMPARE(setextResult.blocks.at(0).startLine, 0);
    QCOMPARE(setextResult.blocks.at(0).endLine, 1);
    QCOMPARE(setextResult.blocks.at(0).slice(setext), QStringLiteral("标题一\n====="));
    QCOMPARE(setextResult.blocks.at(1).slice(setext), QStringLiteral("标题二\n---"));
    QCOMPARE(setextResult.blocks.at(2).startLine, 6);
    QCOMPARE(setextResult.blocks.at(2).endLine, 8);
    QCOMPARE(setextResult.blocks.at(2).slice(setext), QStringLiteral("多行\n标题\n==="));
    verifyInvariants(setext, setextResult);
}

void TestIr::thematicBreakVsSetext()
{
    const QString md = QStringLiteral(
        "---\n"
        "***\n"
        "___\n"
        "- - -\n"
        "* * *\n"
        "_ _ _\n"
        "   ---\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(result.blocks.size(), 7);
    for (const SourceBlock& block : result.blocks) {
        QCOMPARE(static_cast<int>(block.kind),
                 static_cast<int>(SourceBlockKind::ThematicBreak));
    }
    QVERIFY(result.complete);
    verifyInvariants(md, result);

    const QString twoDashes = QStringLiteral("--\n");
    const BlockParseResult twoResult = parseBlocks(twoDashes);
    QCOMPARE(twoResult.blocks.size(), 1);
    QCOMPARE(static_cast<int>(twoResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::Paragraph));

    // 段落后的 --- 是 Setext 标题而非分隔线；*** 则打断段落成为分隔线。
    const QString mixed = QStringLiteral("标题\n---\n\n段落\n***\n");
    const BlockParseResult mixedResult = parseBlocks(mixed);
    QCOMPARE(kindListString(mixedResult.blocks), QStringLiteral("标题,段落,分隔线"));
    QCOMPARE(mixedResult.blocks.at(0).slice(mixed), QStringLiteral("标题\n---"));
    QCOMPARE(mixedResult.blocks.at(1).slice(mixed), QStringLiteral("段落"));
    QCOMPARE(mixedResult.blocks.at(2).slice(mixed), QStringLiteral("***"));
    verifyInvariants(mixed, mixedResult);
}

void TestIr::fencedCodeBlocks()
{
    const QString backtick = QStringLiteral(
        "```cpp\n"
        "# 伪标题\n"
        "| a | b |\n"
        "| --- | --- |\n"
        "- - -\n"
        "```\n"
        "After\n");
    const BlockParseResult backtickResult = parseBlocks(backtick);
    QCOMPARE(backtickResult.blocks.size(), 2);
    QCOMPARE(static_cast<int>(backtickResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::FencedCode));
    QCOMPARE(backtickResult.blocks.at(0).startLine, 0);
    QCOMPARE(backtickResult.blocks.at(0).endLine, 5);
    QCOMPARE(backtickResult.blocks.at(0).slice(backtick),
             QStringLiteral("```cpp\n# 伪标题\n| a | b |\n| --- | --- |\n- - -\n```"));
    QCOMPARE(static_cast<int>(backtickResult.blocks.at(1).kind),
             static_cast<int>(SourceBlockKind::Paragraph));
    QCOMPARE(backtickResult.blocks.at(1).slice(backtick), QStringLiteral("After"));
    QVERIFY(backtickResult.complete);
    verifyInvariants(backtick, backtickResult);

    const QString tilde = QStringLiteral("~~~python\nprint(1)\n~~~\n");
    const BlockParseResult tildeResult = parseBlocks(tilde);
    QCOMPARE(tildeResult.blocks.size(), 1);
    QCOMPARE(static_cast<int>(tildeResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::FencedCode));
    QCOMPARE(tildeResult.blocks.at(0).endLine, 2);
    verifyInvariants(tilde, tildeResult);

    // 四反引号围栏：内部三个反引号不闭合。
    const QString longFence = QStringLiteral(
        "````md\n"
        "```\n"
        "inner\n"
        "```\n"
        "````\n");
    const BlockParseResult longResult = parseBlocks(longFence);
    QCOMPARE(longResult.blocks.size(), 1);
    QCOMPARE(longResult.blocks.at(0).kind, SourceBlockKind::FencedCode);
    QCOMPARE(longResult.blocks.at(0).endLine, 4);
    QCOMPARE(longResult.blocks.at(0).slice(longFence),
             QStringLiteral("````md\n```\ninner\n```\n````"));
    verifyInvariants(longFence, longResult);

    // 长度不足/字符不同的围栏不闭合，延伸到文末（不含尾部空行）。
    const QString unclosedShort = QStringLiteral("````\ncode\n```\n\n");
    const BlockParseResult shortResult = parseBlocks(unclosedShort);
    QCOMPARE(shortResult.blocks.size(), 1);
    QCOMPARE(shortResult.blocks.at(0).kind, SourceBlockKind::FencedCode);
    QCOMPARE(shortResult.blocks.at(0).startLine, 0);
    QCOMPARE(shortResult.blocks.at(0).endLine, 2);
    QCOMPARE(shortResult.blocks.at(0).slice(unclosedShort),
             QStringLiteral("````\ncode\n```"));
    verifyInvariants(unclosedShort, shortResult);

    const QString mismatch = QStringLiteral("```\ncode\n~~~\n");
    const BlockParseResult mismatchResult = parseBlocks(mismatch);
    QCOMPARE(mismatchResult.blocks.size(), 1);
    QCOMPARE(mismatchResult.blocks.at(0).kind, SourceBlockKind::FencedCode);
    QCOMPARE(mismatchResult.blocks.at(0).endLine, 2);
    verifyInvariants(mismatch, mismatchResult);

    // 闭合围栏允许 0..3 缩进与尾随空白；之后恢复正常解析。
    const QString closingSpaces = QStringLiteral("```\ncode\n   ```   \nNext\n");
    const BlockParseResult closingResult = parseBlocks(closingSpaces);
    QCOMPARE(kindListString(closingResult.blocks), QStringLiteral("代码块,段落"));
    QCOMPARE(closingResult.blocks.at(0).endLine, 2);
    QCOMPARE(closingResult.blocks.at(1).slice(closingSpaces), QStringLiteral("Next"));
    verifyInvariants(closingSpaces, closingResult);

    // 围栏内的脚注/链接引用定义不解析为块。
    const QString inside = QStringLiteral("```\n[^1]: no\n[ref]: url\n```\n");
    const BlockParseResult insideResult = parseBlocks(inside);
    QCOMPARE(insideResult.blocks.size(), 1);
    QCOMPARE(insideResult.blocks.at(0).kind, SourceBlockKind::FencedCode);
    QVERIFY(insideResult.complete);
    verifyInvariants(inside, insideResult);

    // 信息串含反引号不是围栏（CommonMark）。
    const QString badInfo = QStringLiteral("``` a`b\n");
    const BlockParseResult badInfoResult = parseBlocks(badInfo);
    QCOMPARE(badInfoResult.blocks.size(), 1);
    QCOMPARE(badInfoResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
}

void TestIr::mathBlocks()
{
    const QString multi = QStringLiteral(
        "$$\n"
        "E = mc^2\n"
        "# 伪标题\n"
        "| a | b |\n"
        "$$\n"
        "\n"
        "段落\n");
    const BlockParseResult multiResult = parseBlocks(multi);
    QCOMPARE(kindListString(multiResult.blocks), QStringLiteral("公式,段落"));
    QCOMPARE(multiResult.blocks.at(0).startLine, 0);
    QCOMPARE(multiResult.blocks.at(0).endLine, 4);
    QCOMPARE(multiResult.blocks.at(0).slice(multi),
             QStringLiteral("$$\nE = mc^2\n# 伪标题\n| a | b |\n$$"));
    QCOMPARE(multiResult.blocks.at(1).slice(multi), QStringLiteral("段落"));
    QVERIFY(multiResult.complete);
    verifyInvariants(multi, multiResult);

    const QString single = QStringLiteral("$$ a + b $$\n");
    const BlockParseResult singleResult = parseBlocks(single);
    QCOMPARE(singleResult.blocks.size(), 1);
    QCOMPARE(singleResult.blocks.at(0).kind, SourceBlockKind::MathBlock);
    QCOMPARE(singleResult.blocks.at(0).startLine, 0);
    QCOMPARE(singleResult.blocks.at(0).endLine, 0);
    verifyInvariants(single, singleResult);

    const QString singleNoSpace = QStringLiteral("$$E=mc^2$$\n");
    const BlockParseResult noSpaceResult = parseBlocks(singleNoSpace);
    QCOMPARE(noSpaceResult.blocks.size(), 1);
    QCOMPARE(noSpaceResult.blocks.at(0).kind, SourceBlockKind::MathBlock);

    // 行内 $ 与单 $ 行不误判为数学块。
    const QString inlineMath = QStringLiteral("文字 $x^2$ 与 $y$ 同行\n$z$\n");
    const BlockParseResult inlineResult = parseBlocks(inlineMath);
    QCOMPARE(inlineResult.blocks.size(), 1);
    QCOMPARE(inlineResult.blocks.at(0).kind, SourceBlockKind::Paragraph);

    // 闭合行末尾带 $$ 亦可闭合。
    const QString closingWithText = QStringLiteral("$$\nx = 1 $$\n\n后文\n");
    const BlockParseResult closingResult = parseBlocks(closingWithText);
    QCOMPARE(kindListString(closingResult.blocks), QStringLiteral("公式,段落"));
    QCOMPARE(closingResult.blocks.at(0).endLine, 1);
    QCOMPARE(closingResult.blocks.at(0).slice(closingWithText), QStringLiteral("$$\nx = 1 $$"));
    verifyInvariants(closingWithText, closingResult);

    // 未闭合数学块延伸到文末。
    const QString unclosed = QStringLiteral("$$\nx = 1\n");
    const BlockParseResult unclosedResult = parseBlocks(unclosed);
    QCOMPARE(unclosedResult.blocks.size(), 1);
    QCOMPARE(unclosedResult.blocks.at(0).kind, SourceBlockKind::MathBlock);
    QCOMPARE(unclosedResult.blocks.at(0).endLine, 1);
    verifyInvariants(unclosed, unclosedResult);

    // 3 空格缩进识别，4 空格为缩进代码（Other）。
    const QString indented = QStringLiteral("   $$\nx\n   $$\n");
    const BlockParseResult indentedResult = parseBlocks(indented);
    QCOMPARE(indentedResult.blocks.size(), 1);
    QCOMPARE(indentedResult.blocks.at(0).kind, SourceBlockKind::MathBlock);
    const QString indentedCode = QStringLiteral("    $$\n    x\n");
    const BlockParseResult codeResult = parseBlocks(indentedCode);
    QCOMPARE(codeResult.blocks.size(), 1);
    QCOMPARE(static_cast<int>(codeResult.blocks.at(0).kind),
             static_cast<int>(SourceBlockKind::Other));
}

void TestIr::gfmTables()
{
    const QString basic = QStringLiteral(
        "| 名称 | 数值 |\n"
        "| :--- | ---: |\n"
        "| 苹果 | 1 |\n"
        "| 香蕉 | 2 |\n"
        "\n"
        "后文\n");
    const BlockParseResult basicResult = parseBlocks(basic);
    QCOMPARE(kindListString(basicResult.blocks), QStringLiteral("表格,段落"));
    QCOMPARE(basicResult.blocks.at(0).startLine, 0);
    QCOMPARE(basicResult.blocks.at(0).endLine, 3);
    QCOMPARE(basicResult.blocks.at(0).slice(basic),
             QStringLiteral("| 名称 | 数值 |\n| :--- | ---: |\n| 苹果 | 1 |\n| 香蕉 | 2 |"));
    QCOMPARE(basicResult.blocks.at(1).slice(basic), QStringLiteral("后文"));
    QVERIFY(basicResult.complete);
    verifyInvariants(basic, basicResult);

    // 转义 \| 与行内代码 | 不拆列（包括表头）。
    const QString tricky = QStringLiteral(
        "| `a|b` | 列B |\n"
        "| --- | --- |\n"
        "| x \\| y | `p|q` |\n");
    const BlockParseResult trickyResult = parseBlocks(tricky);
    QCOMPARE(trickyResult.blocks.size(), 1);
    QCOMPARE(trickyResult.blocks.at(0).kind, SourceBlockKind::Table);
    QCOMPARE(trickyResult.blocks.at(0).endLine, 2);
    QCOMPARE(trickyResult.blocks.at(0).slice(tricky),
             QStringLiteral("| `a|b` | 列B |\n| --- | --- |\n| x \\| y | `p|q` |"));
    verifyInvariants(tricky, trickyResult);

    // 无首尾竖线的表格。
    const QString noOuterPipes = QStringLiteral("a | b\n--- | ---\n1 | 2\n");
    const BlockParseResult noOuterResult = parseBlocks(noOuterPipes);
    QCOMPARE(noOuterResult.blocks.size(), 1);
    QCOMPARE(noOuterResult.blocks.at(0).kind, SourceBlockKind::Table);
    QCOMPARE(noOuterResult.blocks.at(0).endLine, 2);
    verifyInvariants(noOuterPipes, noOuterResult);

    // 空行结束表格：空行后的单行管道文本为普通段落。
    const QString blankEnds = QStringLiteral(
        "| a | b |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n"
        "\n"
        "| 3 | 4 |\n");
    const BlockParseResult blankResult = parseBlocks(blankEnds);
    QCOMPARE(kindListString(blankResult.blocks), QStringLiteral("表格,段落"));
    QCOMPARE(blankResult.blocks.at(0).endLine, 2);
    QCOMPARE(blankResult.blocks.at(1).startLine, 4);
    QCOMPARE(blankResult.blocks.at(1).slice(blankEnds), QStringLiteral("| 3 | 4 |"));
    verifyInvariants(blankEnds, blankResult);

    // 列数不匹配不是表格；不是分隔行也不是表格。
    const QString mismatchCols = QStringLiteral("| a | b |\n| --- |\n| 1 | 2 |\n");
    const BlockParseResult mismatchResult = parseBlocks(mismatchCols);
    QCOMPARE(mismatchResult.blocks.size(), 1);
    QCOMPARE(mismatchResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    const QString badDelimiter = QStringLiteral("| a | b |\n| xx | yy |\n");
    const BlockParseResult badDelimiterResult = parseBlocks(badDelimiter);
    QCOMPARE(badDelimiterResult.blocks.size(), 1);
    QCOMPARE(badDelimiterResult.blocks.at(0).kind, SourceBlockKind::Paragraph);

    // 列表项打断表格。
    const QString listInterrupt = QStringLiteral(
        "| a | b |\n"
        "| --- | --- |\n"
        "- item\n");
    const BlockParseResult listInterruptResult = parseBlocks(listInterrupt);
    QCOMPARE(kindListString(listInterruptResult.blocks), QStringLiteral("表格,列表"));
    QCOMPARE(listInterruptResult.blocks.at(0).endLine, 1);
    verifyInvariants(listInterrupt, listInterruptResult);

    // 表格紧跟段落（无空行）时打断段落。
    const QString afterPara = QStringLiteral("段落\n| a | b |\n| --- | --- |\n| 1 | 2 |\n");
    const BlockParseResult afterParaResult = parseBlocks(afterPara);
    QCOMPARE(kindListString(afterParaResult.blocks), QStringLiteral("段落,表格"));
    QCOMPARE(afterParaResult.blocks.at(0).slice(afterPara), QStringLiteral("段落"));
    QCOMPARE(afterParaResult.blocks.at(1).startLine, 1);
    QCOMPARE(afterParaResult.blocks.at(1).endLine, 3);
    verifyInvariants(afterPara, afterParaResult);
}

void TestIr::listsAndContinuations()
{
    const QString unordered = QStringLiteral("- a\n- b\n* c\n+ d\n");
    const BlockParseResult unorderedResult = parseBlocks(unordered);
    QCOMPARE(unorderedResult.blocks.size(), 1);
    QCOMPARE(unorderedResult.blocks.at(0).kind, SourceBlockKind::List);
    QCOMPARE(unorderedResult.blocks.at(0).startLine, 0);
    QCOMPARE(unorderedResult.blocks.at(0).endLine, 3);
    QVERIFY(unorderedResult.complete);
    verifyInvariants(unordered, unorderedResult);

    const QString ordered = QStringLiteral("1. one\n2. two\n10) ten\n");
    const BlockParseResult orderedResult = parseBlocks(ordered);
    QCOMPARE(orderedResult.blocks.size(), 1);
    QCOMPARE(orderedResult.blocks.at(0).kind, SourceBlockKind::List);
    QCOMPARE(orderedResult.blocks.at(0).endLine, 2);
    verifyInvariants(ordered, orderedResult);

    const QString tasks = QStringLiteral("- [ ] todo\n- [x] done\n");
    const BlockParseResult taskResult = parseBlocks(tasks);
    QCOMPARE(taskResult.blocks.size(), 1);
    QCOMPARE(taskResult.blocks.at(0).kind, SourceBlockKind::List);
    verifyInvariants(tasks, taskResult);

    const QString nested = QStringLiteral(
        "- 第一项\n"
        "  续行\n"
        "  - 嵌套\n"
        "    嵌套续行\n"
        "\n"
        "- 第二项\n"
        "\n"
        "  松列表段落\n"
        "\n"
        "- [ ] 任务\n");
    const BlockParseResult nestedResult = parseBlocks(nested);
    QCOMPARE(nestedResult.blocks.size(), 1);
    QCOMPARE(nestedResult.blocks.at(0).kind, SourceBlockKind::List);
    QCOMPARE(nestedResult.blocks.at(0).startLine, 0);
    QCOMPARE(nestedResult.blocks.at(0).endLine, 9);
    QCOMPARE(nestedResult.blocks.at(0).slice(nested), nested.left(nested.size() - 1));
    QVERIFY(nestedResult.complete);
    verifyInvariants(nested, nestedResult);

    // 未缩进普通行终止列表（即使没有空行）；空行后普通段落亦终止。
    const QString stopDirect = QStringLiteral("- item\nparagraph\n");
    const BlockParseResult stopDirectResult = parseBlocks(stopDirect);
    QCOMPARE(kindListString(stopDirectResult.blocks), QStringLiteral("列表,段落"));
    QCOMPARE(stopDirectResult.blocks.at(0).endLine, 0);
    QCOMPARE(stopDirectResult.blocks.at(1).startLine, 1);
    verifyInvariants(stopDirect, stopDirectResult);

    const QString stopBlank = QStringLiteral("- item\n\nparagraph\n");
    const BlockParseResult stopBlankResult = parseBlocks(stopBlank);
    QCOMPARE(kindListString(stopBlankResult.blocks), QStringLiteral("列表,段落"));
    QCOMPARE(stopBlankResult.blocks.at(0).endLine, 0);
    QCOMPARE(stopBlankResult.blocks.at(1).startLine, 2);
    verifyInvariants(stopBlank, stopBlankResult);

    // 分隔线与列表的边界。
    const QString hrAfter = QStringLiteral("- item\n---\n");
    const BlockParseResult hrAfterResult = parseBlocks(hrAfter);
    QCOMPARE(kindListString(hrAfterResult.blocks), QStringLiteral("列表,分隔线"));
    verifyInvariants(hrAfter, hrAfterResult);

    const QString blankHr = QStringLiteral("* item\n\n---\n");
    const BlockParseResult blankHrResult = parseBlocks(blankHr);
    QCOMPARE(kindListString(blankHrResult.blocks), QStringLiteral("列表,分隔线"));
    verifyInvariants(blankHr, blankHrResult);

    // 列表内的缩进围栏作为整体块的一部分。
    const QString fenceInList = QStringLiteral("- item\n  ```\n  code\n  ```\n");
    const BlockParseResult fenceListResult = parseBlocks(fenceInList);
    QCOMPARE(fenceListResult.blocks.size(), 1);
    QCOMPARE(fenceListResult.blocks.at(0).kind, SourceBlockKind::List);
    QCOMPARE(fenceListResult.blocks.at(0).endLine, 3);
    verifyInvariants(fenceInList, fenceListResult);

    // 列表项内的标题行缩进续行不拆块。
    const QString headingContinuation = QStringLiteral("- item\n  # not top heading\n");
    const BlockParseResult headingContResult = parseBlocks(headingContinuation);
    QCOMPARE(headingContResult.blocks.size(), 1);
    QCOMPARE(headingContResult.blocks.at(0).kind, SourceBlockKind::List);
    verifyInvariants(headingContinuation, headingContResult);
}

void TestIr::blockQuotes()
{
    const QString lazy = QStringLiteral(
        "> 第一行\n"
        "> 第二行\n"
        "惰性续行\n"
        "\n"
        "段落\n");
    const BlockParseResult lazyResult = parseBlocks(lazy);
    QCOMPARE(kindListString(lazyResult.blocks), QStringLiteral("引用,段落"));
    QCOMPARE(lazyResult.blocks.at(0).startLine, 0);
    QCOMPARE(lazyResult.blocks.at(0).endLine, 2);
    QCOMPARE(lazyResult.blocks.at(0).slice(lazy),
             QStringLiteral("> 第一行\n> 第二行\n惰性续行"));
    QCOMPARE(lazyResult.blocks.at(1).startLine, 4);
    QVERIFY(lazyResult.complete);
    verifyInvariants(lazy, lazyResult);

    // 带空引用行（>）的连续引用。
    const QString internalBlank = QStringLiteral("> a\n>\n> b\n");
    const BlockParseResult internalResult = parseBlocks(internalBlank);
    QCOMPARE(internalResult.blocks.size(), 1);
    QCOMPARE(internalResult.blocks.at(0).kind, SourceBlockKind::BlockQuote);
    QCOMPARE(internalResult.blocks.at(0).endLine, 2);
    verifyInvariants(internalBlank, internalResult);

    // 未标记空行分隔两个引用块。
    const QString separate = QStringLiteral("> a\n\n> b\n");
    const BlockParseResult separateResult = parseBlocks(separate);
    QCOMPARE(separateResult.blocks.size(), 2);
    QCOMPARE(kindListString(separateResult.blocks), QStringLiteral("引用,引用"));
    QCOMPARE(separateResult.blocks.at(0).slice(separate), QStringLiteral("> a"));
    QCOMPARE(separateResult.blocks.at(1).slice(separate), QStringLiteral("> b"));
    verifyInvariants(separate, separateResult);

    // 引用内部含代码/列表/标题，整体作为引用块。
    const QString rich = QStringLiteral(
        "> # 标题\n"
        "> - 项\n"
        "> ```\n"
        "> code\n"
        "> ```\n");
    const BlockParseResult richResult = parseBlocks(rich);
    QCOMPARE(richResult.blocks.size(), 1);
    QCOMPARE(richResult.blocks.at(0).kind, SourceBlockKind::BlockQuote);
    QCOMPARE(richResult.blocks.at(0).endLine, 4);
    verifyInvariants(rich, richResult);

    // 引用被未标记的标题/列表打断；围栏内容不允许惰性续行。
    const QString interrupted = QStringLiteral("> quote\n# heading\n\n> quote2\n- item\n");
    const BlockParseResult interruptedResult = parseBlocks(interrupted);
    QCOMPARE(kindListString(interruptedResult.blocks),
             QStringLiteral("引用,标题,引用,列表"));
    verifyInvariants(interrupted, interruptedResult);

    const QString afterFence = QStringLiteral("> ```\n> code\n> ```\nplain\n");
    const BlockParseResult afterFenceResult = parseBlocks(afterFence);
    QCOMPARE(kindListString(afterFenceResult.blocks), QStringLiteral("引用,段落"));
    QCOMPARE(afterFenceResult.blocks.at(0).endLine, 2);
    QCOMPARE(afterFenceResult.blocks.at(1).startLine, 3);
    verifyInvariants(afterFence, afterFenceResult);

    // 引用后的表格头不应被吞为惰性续行。
    const QString quoteThenTable = QStringLiteral("> quote\n| a | b |\n| --- | --- |\n| 1 | 2 |\n");
    const BlockParseResult quoteTableResult = parseBlocks(quoteThenTable);
    QCOMPARE(kindListString(quoteTableResult.blocks), QStringLiteral("引用,表格"));
    QCOMPARE(quoteTableResult.blocks.at(1).startLine, 1);
    QCOMPARE(quoteTableResult.blocks.at(1).endLine, 3);
    verifyInvariants(quoteThenTable, quoteTableResult);
}

void TestIr::paragraphsAndInterrupts()
{
    const QString hardBreak = QStringLiteral("第一行  \n第二行\n第三行\n");
    const BlockParseResult hardResult = parseBlocks(hardBreak);
    QCOMPARE(hardResult.blocks.size(), 1);
    QCOMPARE(hardResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    QCOMPARE(hardResult.blocks.at(0).startLine, 0);
    QCOMPARE(hardResult.blocks.at(0).endLine, 2);
    QCOMPARE(hardResult.blocks.at(0).slice(hardBreak), QStringLiteral("第一行  \n第二行\n第三行"));
    verifyInvariants(hardBreak, hardResult);

    const QString twoParas = QStringLiteral("段落一\n\n段落二\n");
    const BlockParseResult twoResult = parseBlocks(twoParas);
    QCOMPARE(twoResult.blocks.size(), 2);
    QCOMPARE(twoResult.blocks.at(0).slice(twoParas), QStringLiteral("段落一"));
    QCOMPARE(twoResult.blocks.at(1).slice(twoParas), QStringLiteral("段落二"));
    verifyInvariants(twoParas, twoResult);

    // 块起始构造打断段落。
    const QString interrupts = QStringLiteral(
        "段落\n"
        "# 标题\n"
        "正文\n"
        "> 引用\n"
        "\n"
        "更多\n"
        "- 列表\n"
        "结束\n");
    const BlockParseResult interruptsResult = parseBlocks(interrupts);
    QCOMPARE(kindListString(interruptsResult.blocks),
             QStringLiteral("段落,标题,段落,引用,段落,列表,段落"));
    verifyInvariants(interrupts, interruptsResult);

    const QString mathInterrupt = QStringLiteral("段落\n$$\nx\n$$\n");
    const BlockParseResult mathResult = parseBlocks(mathInterrupt);
    QCOMPARE(kindListString(mathResult.blocks), QStringLiteral("段落,公式"));
    verifyInvariants(mathInterrupt, mathResult);

    // 缩进代码不能打断段落（CommonMark）：缩进行成为段落续行。
    const QString indentedContinuation = QStringLiteral("段落\n    indented continuation\n");
    const BlockParseResult indentedResult = parseBlocks(indentedContinuation);
    QCOMPARE(indentedResult.blocks.size(), 1);
    QCOMPARE(indentedResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    QCOMPARE(indentedResult.blocks.at(0).endLine, 1);
    QVERIFY(indentedResult.complete);
    verifyInvariants(indentedContinuation, indentedResult);
}

void TestIr::linkRefDefinitions()
{
    const QString single = QStringLiteral("[ref]: https://example.com \"标题\"\n\n正文 [ref]\n");
    const BlockParseResult singleResult = parseBlocks(single);
    QCOMPARE(kindListString(singleResult.blocks), QStringLiteral("链接引用定义,段落"));
    QCOMPARE(singleResult.blocks.at(0).startLine, 0);
    QCOMPARE(singleResult.blocks.at(0).endLine, 0);
    QCOMPARE(singleResult.blocks.at(0).slice(single),
             QStringLiteral("[ref]: https://example.com \"标题\""));
    QCOMPARE(singleResult.blocks.at(1).slice(single), QStringLiteral("正文 [ref]"));
    QVERIFY(!singleResult.complete);
    QVERIFY(singleResult.warning.contains(QStringLiteral("链接引用")));
    QVERIFY(!isSupportedForInlineEdit(SourceBlockKind::LinkRefDefinition));
    verifyInvariants(single, singleResult);

    const QString adjacent = QStringLiteral("[a]: https://a\n[b]: https://b\n\n正文\n");
    const BlockParseResult adjacentResult = parseBlocks(adjacent);
    QCOMPARE(kindListString(adjacentResult.blocks),
             QStringLiteral("链接引用定义,链接引用定义,段落"));
    QCOMPARE(adjacentResult.blocks.at(0).slice(adjacent), QStringLiteral("[a]: https://a"));
    QCOMPARE(adjacentResult.blocks.at(1).slice(adjacent), QStringLiteral("[b]: https://b"));
    QVERIFY(!adjacentResult.complete);
    verifyInvariants(adjacent, adjacentResult);

    const QString withTitle = QStringLiteral(
        "[ref]: https://x\n"
        "  \"Title\"\n"
        "\n"
        "正文\n");
    const BlockParseResult titleResult = parseBlocks(withTitle);
    QCOMPARE(kindListString(titleResult.blocks), QStringLiteral("链接引用定义,段落"));
    QCOMPARE(titleResult.blocks.at(0).endLine, 1);
    QCOMPARE(titleResult.blocks.at(0).slice(withTitle),
             QStringLiteral("[ref]: https://x\n  \"Title\""));
    verifyInvariants(withTitle, titleResult);

    // 普通行内链接/空目标不是链接引用定义。
    const QString inlineLinks = QStringLiteral("[text](https://x)\n[bar]:\n");
    const BlockParseResult inlineResult = parseBlocks(inlineLinks);
    QCOMPARE(inlineResult.blocks.size(), 1);
    QCOMPARE(inlineResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    QVERIFY(inlineResult.complete);
    verifyInvariants(inlineLinks, inlineResult);
}

void TestIr::footnoteDefinitionsAndGroups()
{
    const QString single = QStringLiteral(
        "正文[^1]。\n"
        "\n"
        "[^1]: 脚注内容\n"
        "    续行内容\n"
        "\n"
        "后文\n");
    const BlockParseResult singleResult = parseBlocks(single);
    QCOMPARE(kindListString(singleResult.blocks), QStringLiteral("段落,脚注,段落"));
    QCOMPARE(singleResult.blocks.at(1).startLine, 2);
    QCOMPARE(singleResult.blocks.at(1).endLine, 3);
    QCOMPARE(singleResult.blocks.at(1).slice(single),
             QStringLiteral("[^1]: 脚注内容\n    续行内容"));
    QCOMPARE(singleResult.blocks.at(2).startLine, 5);
    QVERIFY(singleResult.complete);
    QVERIFY(singleResult.warning.isEmpty());
    QVERIFY(isSupportedForInlineEdit(SourceBlockKind::FootnoteDefinition));
    verifyInvariants(single, singleResult);

    // 脚注定义内部空行 + 4 空格续行属于同一块。
    const QString blankContinuation = QStringLiteral("[^a]: 第一段\n\n    第二段\n");
    const BlockParseResult blankResult = parseBlocks(blankContinuation);
    QCOMPARE(blankResult.blocks.size(), 1);
    QCOMPARE(blankResult.blocks.at(0).kind, SourceBlockKind::FootnoteDefinition);
    QCOMPARE(blankResult.blocks.at(0).startLine, 0);
    QCOMPARE(blankResult.blocks.at(0).endLine, 2);
    QCOMPARE(blankResult.blocks.at(0).slice(blankContinuation),
             QStringLiteral("[^a]: 第一段\n\n    第二段"));
    QVERIFY(blankResult.complete);
    verifyInvariants(blankContinuation, blankResult);

    // 同组多个连续脚注（空行分隔仍为同一组）不触发降级。
    const QString sameGroup = QStringLiteral("[^1]: one\n\n[^2]: two\n");
    const BlockParseResult sameResult = parseBlocks(sameGroup);
    QCOMPARE(kindListString(sameResult.blocks), QStringLiteral("脚注,脚注"));
    QCOMPARE(sameResult.blocks.at(0).slice(sameGroup), QStringLiteral("[^1]: one"));
    QCOMPARE(sameResult.blocks.at(1).slice(sameGroup), QStringLiteral("[^2]: two"));
    QVERIFY(sameResult.complete);
    QVERIFY(sameResult.warning.isEmpty());
    verifyInvariants(sameGroup, sameResult);

    // 脚注分散为多组 → 整篇回退提示。
    const QString multiGroup = QStringLiteral(
        "[^1]: one\n"
        "\n"
        "中间段落\n"
        "\n"
        "[^2]: two\n");
    const BlockParseResult multiResult = parseBlocks(multiGroup);
    QCOMPARE(kindListString(multiResult.blocks), QStringLiteral("脚注,段落,脚注"));
    QVERIFY(!multiResult.complete);
    QVERIFY(multiResult.warning.contains(QStringLiteral("脚注")));
    QVERIFY(multiResult.warning.contains(QStringLiteral("多组")));
    verifyInvariants(multiGroup, multiResult);

    // 非续行的普通行终止脚注定义。
    const QString stop = QStringLiteral("[^1]: def\nnext paragraph\n");
    const BlockParseResult stopResult = parseBlocks(stop);
    QCOMPARE(kindListString(stopResult.blocks), QStringLiteral("脚注,段落"));
    QCOMPARE(stopResult.blocks.at(0).endLine, 0);
    QCOMPARE(stopResult.blocks.at(1).startLine, 1);
    verifyInvariants(stop, stopResult);

    // 围栏内 [^1]: 不解析。
    const QString inFence = QStringLiteral("```\n[^1]: not footnote\n```\n");
    const BlockParseResult inFenceResult = parseBlocks(inFence);
    QCOMPARE(inFenceResult.blocks.size(), 1);
    QCOMPARE(inFenceResult.blocks.at(0).kind, SourceBlockKind::FencedCode);
    QVERIFY(inFenceResult.complete);
}

void TestIr::htmlBlocksAndUnsupported()
{
    const QString div = QStringLiteral(
        "<div class=\"x\">\n"
        "hello\n"
        "</div>\n"
        "\n"
        "正文\n");
    const BlockParseResult divResult = parseBlocks(div);
    QCOMPARE(kindListString(divResult.blocks), QStringLiteral("HTML 块,段落"));
    QCOMPARE(divResult.blocks.at(0).startLine, 0);
    QCOMPARE(divResult.blocks.at(0).endLine, 2);
    QCOMPARE(divResult.blocks.at(0).slice(div),
             QStringLiteral("<div class=\"x\">\nhello\n</div>"));
    QVERIFY(!divResult.complete);
    QVERIFY(divResult.warning.contains(QStringLiteral("HTML")));
    QVERIFY(!isSupportedForInlineEdit(SourceBlockKind::HtmlBlock));
    verifyInvariants(div, divResult);

    const QString comment = QStringLiteral("<!-- 注释 -->\n第二行\n\n段落\n");
    const BlockParseResult commentResult = parseBlocks(comment);
    QCOMPARE(kindListString(commentResult.blocks), QStringLiteral("HTML 块,段落"));
    QCOMPARE(commentResult.blocks.at(0).endLine, 1);
    QVERIFY(!commentResult.complete);
    verifyInvariants(comment, commentResult);

    const QString unclosed = QStringLiteral("<section>\ncontent\n");
    const BlockParseResult unclosedResult = parseBlocks(unclosed);
    QCOMPARE(unclosedResult.blocks.size(), 1);
    QCOMPARE(unclosedResult.blocks.at(0).kind, SourceBlockKind::HtmlBlock);
    QCOMPARE(unclosedResult.blocks.at(0).endLine, 1);
    verifyInvariants(unclosed, unclosedResult);

    // 自动链接与"小于号"行不是 HTML 块；行内 HTML 留在段落内。
    const QString autolink = QStringLiteral("<https://example.com>\n<user@example.com>\n<3\n");
    const BlockParseResult autoResult = parseBlocks(autolink);
    QCOMPARE(autoResult.blocks.size(), 1);
    QCOMPARE(autoResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    QVERIFY(autoResult.complete);
    verifyInvariants(autolink, autoResult);

    const QString inlineHtml = QStringLiteral("文字 <span>高亮</span> 继续\n");
    const BlockParseResult inlineResult = parseBlocks(inlineHtml);
    QCOMPARE(inlineResult.blocks.size(), 1);
    QCOMPARE(inlineResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    QVERIFY(inlineResult.complete);
    verifyInvariants(inlineHtml, inlineResult);
}

void TestIr::indentedCodeIsOther()
{
    const QString md = QStringLiteral("    code\n    more\n\npara\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(kindListString(result.blocks), QStringLiteral("其他块,段落"));
    QCOMPARE(result.blocks.at(0).startLine, 0);
    QCOMPARE(result.blocks.at(0).endLine, 1);
    QCOMPARE(result.blocks.at(0).slice(md), QStringLiteral("    code\n    more"));
    QCOMPARE(result.blocks.at(1).slice(md), QStringLiteral("para"));
    QVERIFY(!result.complete);
    QVERIFY(result.warning.contains(QStringLiteral("不支持")));
    QVERIFY(!isSupportedForInlineEdit(SourceBlockKind::Other));
    verifyInvariants(md, result);

    const QString tabIndented = QStringLiteral("\tcode\n");
    const BlockParseResult tabResult = parseBlocks(tabIndented);
    QCOMPARE(tabResult.blocks.size(), 1);
    QCOMPARE(tabResult.blocks.at(0).kind, SourceBlockKind::Other);
    QVERIFY(!tabResult.complete);

    // 空行连接两个缩进段时保持一块；尾随空行不进入块。
    const QString withBlank = QStringLiteral("    a\n\n    b\nnext\n");
    const BlockParseResult blankResult = parseBlocks(withBlank);
    QCOMPARE(kindListString(blankResult.blocks), QStringLiteral("其他块,段落"));
    QCOMPARE(blankResult.blocks.at(0).startLine, 0);
    QCOMPARE(blankResult.blocks.at(0).endLine, 2);
    QCOMPARE(blankResult.blocks.at(0).slice(withBlank), QStringLiteral("    a\n\n    b"));
    verifyInvariants(withBlank, blankResult);
}

void TestIr::mixedDocumentKindsAndInvariants()
{
    const QString md = QStringLiteral(
        "---\n"
        "title: 青墨\n"
        "---\n"
        "\n"
        "# 一级标题\n"
        "\n"
        "段落第一行  \n"
        "段落第二行\n"
        "\n"
        "- 列表一\n"
        "  - 嵌套\n"
        "- [x] 任务\n"
        "\n"
        "> 引用行\n"
        "> 第二行\n"
        "\n"
        "```cpp\n"
        "int main() {}\n"
        "```\n"
        "\n"
        "| 列A | 列B |\n"
        "| --- | --- |\n"
        "| a\\|b | `x|y` |\n"
        "\n"
        "$$\n"
        "E = mc^2\n"
        "$$\n"
        "\n"
        "***\n"
        "\n"
        "[^1]: 脚注定义\n"
        "    续行\n"
        "\n"
        "## 二级标题\n"
        "\n"
        "最后一段。\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(kindListString(result.blocks),
             QStringLiteral("Front Matter,标题,段落,列表,引用,代码块,表格,公式,分隔线,脚注,标题,段落"));
    QVERIFY(result.complete);
    QVERIFY(result.warning.isEmpty());
    verifyInvariants(md, result);

    // 每个块替换为不同文本后，块外前缀/后缀逐字符不变。
    for (const SourceBlock& block : result.blocks) {
        QString out;
        const QString replacement = QStringLiteral("替换块");
        QVERIFY(replaceBlock(md, block, replacement, &out));
        QCOMPARE(out, md.left(block.startOffset) + replacement + md.mid(block.endOffset));
        QVERIFY(out.startsWith(md.left(block.startOffset)));
        QVERIFY(out.endsWith(md.mid(block.endOffset)));
        // 幂等：用原块文本替换应还原原文。
        QString same;
        QVERIFY(replaceBlock(md, block, block.slice(md), &same));
        QCOMPARE(same, md);
    }
}

void TestIr::offsetsAndGaps()
{
    const QString md = QStringLiteral("\n\n段落一\n\n\n段落二\n\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(result.blocks.size(), 2);
    const int firstPos = md.indexOf(QStringLiteral("段落一"));
    const int secondPos = md.indexOf(QStringLiteral("段落二"));
    QCOMPARE(result.blocks.at(0).startOffset, firstPos);
    QCOMPARE(result.blocks.at(0).endOffset, firstPos + QStringLiteral("段落一").size());
    QCOMPARE(result.blocks.at(1).startOffset, secondPos);
    QCOMPARE(result.blocks.at(1).endOffset, secondPos + QStringLiteral("段落二").size());
    QCOMPARE(result.blocks.at(0).startLine, 2);
    QCOMPARE(result.blocks.at(1).startLine, 5);
    QCOMPARE(result.blocks.at(0).slice(md), QStringLiteral("段落一"));
    QCOMPARE(result.blocks.at(1).slice(md), QStringLiteral("段落二"));

    // 首尾空行不在任何块内。
    QVERIFY(blockAtOffset(result, 0) == nullptr);
    QVERIFY(blockAtLine(result, 0) == nullptr);
    QVERIFY(blockAtLine(result, 1) == nullptr);
    QVERIFY(blockAtOffset(result, firstPos) == &result.blocks.at(0));
    QVERIFY(blockAtOffset(result, result.blocks.at(0).endOffset) == nullptr);
    QVERIFY(blockAtLine(result, 3) == nullptr);
    QVERIFY(blockAtLine(result, 4) == nullptr);
    QVERIFY(blockAtLine(result, 6) == nullptr);
    QVERIFY(blockAtLine(result, 7) == nullptr);
    verifyInvariants(md, result);

    const QString noTrailingNewline = QStringLiteral("结尾无换行");
    const BlockParseResult finalResult = parseBlocks(noTrailingNewline);
    QCOMPARE(finalResult.blocks.size(), 1);
    QCOMPARE(finalResult.blocks.at(0).endOffset, noTrailingNewline.size());
    QCOMPARE(finalResult.blocks.at(0).slice(noTrailingNewline), noTrailingNewline);
    verifyInvariants(noTrailingNewline, finalResult);
}

void TestIr::replaceBlockMinimalAndBounds()
{
    const QString md = QStringLiteral(
        "---\n"
        "title: t\n"
        "---\n"
        "\n"
        "# 标题\n"
        "\n"
        "第一段  \n"
        "第二行\n"
        "\n"
        "- a\n"
        "- b\n");
    SourceBlockModel model(md);
    QCOMPARE(model.blockCount(), 4);
    const SourceBlock* paragraph = model.blockAtLine(6);
    QVERIFY(paragraph != nullptr);
    QCOMPARE(paragraph->kind, SourceBlockKind::Paragraph);

    const QString replacement = QStringLiteral("新段落 😀\n含 `代码` 与 **强调**");
    QString out;
    QVERIFY(replaceBlock(md, *paragraph, replacement, &out));
    QCOMPARE(out, md.left(paragraph->startOffset) + replacement + md.mid(paragraph->endOffset));
    QVERIFY(out.startsWith(QStringLiteral("---\ntitle: t\n---\n\n# 标题\n\n")));
    QVERIFY(out.endsWith(QStringLiteral("\n\n- a\n- b\n")));
    // 仅目标块变化；重新解析后目标块内容一致。
    const BlockParseResult reparsed = parseBlocks(out);
    verifyInvariants(out, reparsed);
    QCOMPARE(reparsed.blocks.at(2).slice(out), replacement);

    // 模型 API：按下标替换与幂等替换。
    bool ok = false;
    const QString viaModel = model.replacedText(2, replacement, &ok);
    QVERIFY(ok);
    QCOMPARE(viaModel, out);
    QString sameOut;
    QVERIFY(model.replaceBlock(*paragraph, paragraph->slice(md), &sameOut));
    QCOMPARE(sameOut, md);
    QVERIFY(model.replaceBlock(3, QStringLiteral("替换列表"), &sameOut));
    QCOMPARE(sameOut, md.left(model.blocks().at(3).startOffset)
                       + QStringLiteral("替换列表") + md.mid(model.blocks().at(3).endOffset));

    // 空文本替换：仅删除目标区间，保留块外与分隔空白。
    QString removed;
    QVERIFY(replaceBlock(md, *paragraph, QString(), &removed));
    QCOMPARE(removed, md.left(paragraph->startOffset) + md.mid(paragraph->endOffset));
    QVERIFY(removed.endsWith(QStringLiteral("\n\n- a\n- b\n")));

    // 越界与非法参数：返回 false 且不写出结果；outText 为空时仅校验。
    const QString sentinel = QStringLiteral("SENTINEL");
    QString untouched = sentinel;
    SourceBlock bad;
    bad.startOffset = -1;
    bad.endOffset = 3;
    bad.startLine = 0;
    bad.endLine = 0;
    QVERIFY(!replaceBlock(md, bad, QStringLiteral("x"), &untouched));
    QCOMPARE(untouched, sentinel);
    QVERIFY(!replaceBlock(md, bad, QStringLiteral("x"), nullptr));

    bad.startOffset = 0;
    bad.endOffset = md.size() + 1;
    QVERIFY(!replaceBlock(md, bad, QStringLiteral("x"), &untouched));
    QCOMPARE(untouched, sentinel);

    bad.startOffset = 5;
    bad.endOffset = 4;
    QVERIFY(!replaceBlock(md, bad, QStringLiteral("x"), nullptr));
    bad.startOffset = 0;
    bad.endOffset = 1;
    bad.startLine = 1;
    bad.endLine = 0;
    QVERIFY(!replaceBlock(md, bad, QStringLiteral("x"), nullptr));

    // 模型越界下标。
    QVERIFY(!model.replaceBlock(-1, QStringLiteral("x"), &untouched));
    QVERIFY(!model.replaceBlock(model.blockCount(), QStringLiteral("x"), &untouched));
    QCOMPARE(untouched, sentinel);
    ok = true;
    QCOMPARE(model.replacedText(-1, QStringLiteral("x"), &ok), QString());
    QVERIFY(!ok);
    QVERIFY(model.blockText(-1).isEmpty());
    QVERIFY(model.blockText(model.blockCount()).isEmpty());

    // 允许手工构造合法区间（无需 parse 得到）。
    SourceBlock manual;
    manual.startOffset = 0;
    manual.endOffset = 3;
    manual.startLine = 0;
    manual.endLine = 0;
    QString manualOut;
    QVERIFY(replaceBlock(QStringLiteral("abc-def"), manual, QStringLiteral("XYZ"), &manualOut));
    QCOMPARE(manualOut, QStringLiteral("XYZ-def"));
    // outText == nullptr 合法路径。
    QVERIFY(replaceBlock(md, model.blocks().at(0), QStringLiteral("x"), nullptr));
}

void TestIr::blockLookups()
{
    const QString md = QStringLiteral(
        "# 标题\n"
        "\n"
        "第一段\n"
        "第二段\n"
        "\n"
        "- a\n"
        "\n"
        "  续行\n"
        "\n"
        "- b\n"
        "\n");
    SourceBlockModel model(md);
    verifyInvariants(md, model.result());
    QCOMPARE(model.blockCount(), 3);
    QCOMPARE(model.blocks().at(0).kind, SourceBlockKind::Heading);
    QCOMPARE(model.blocks().at(1).kind, SourceBlockKind::Paragraph);
    QCOMPARE(model.blocks().at(2).kind, SourceBlockKind::List);
    QCOMPARE(model.blocks().at(2).startLine, 5);
    QCOMPARE(model.blocks().at(2).endLine, 9);

    // 松列表内部空行（第 6、8 行）归列表块。
    QCOMPARE(model.blockIndexAtLine(6), 2);
    QVERIFY(model.blockAtLine(6) == &model.blocks().at(2));
    QCOMPARE(model.blockIndexAtLine(8), 2);
    // 块间空行与越界返回空。
    QCOMPARE(model.blockIndexAtLine(1), -1);
    QCOMPARE(model.blockIndexAtLine(4), -1);
    QCOMPARE(model.blockIndexAtLine(10), -1);
    QCOMPARE(model.blockIndexAtLine(-1), -1);
    QCOMPARE(model.blockIndexAtLine(999), -1);
    QVERIFY(model.blockAtLine(1) == nullptr);
    QVERIFY(model.blockAtLine(-1) == nullptr);
    QVERIFY(model.blockAtLine(999) == nullptr);

    // 偏移边界查询：起点命中、末字符命中、endOffset 落空、间隔与越界落空。
    for (const SourceBlock& block : model.blocks()) {
        QCOMPARE(model.blockIndexAtOffset(block.startOffset), block.index);
        QCOMPARE(model.blockIndexAtOffset(block.endOffset - 1), block.index);
        QCOMPARE(model.blockIndexAtOffset(block.endOffset), -1);
        QVERIFY(model.blockAtOffset(block.startOffset) == &block);
        QVERIFY(model.blockText(block.index) == block.slice(md));
    }
    QCOMPARE(model.blockIndexAtOffset(-1), -1);
    QCOMPARE(model.blockIndexAtOffset(md.size()), -1);
    QCOMPARE(model.blockIndexAtOffset(md.indexOf(QStringLiteral("第二段")) - 5), -1);
    QVERIFY(model.blockAtOffset(md.indexOf(QStringLiteral("第二段"))) != nullptr);
    QCOMPARE(model.blockAtOffset(md.indexOf(QStringLiteral("第二段")))->index, 1);

    // BlockParseResult 成员便捷查询与模型一致。
    const BlockParseResult& parsed = model.result();
    QCOMPARE(parsed.blockIndexAtLine(6), 2);
    QCOMPARE(parsed.blockIndexAtLine(1), -1);
    QCOMPARE(parsed.blockIndexAtOffset(model.blocks().at(0).startOffset), 0);
    QCOMPARE(parsed.blockIndexAtOffset(-1), -1);
    QVERIFY(parsed.blockAtLine(6) == &model.blocks().at(2));
    QVERIFY(parsed.blockAtLine(1) == nullptr);
    QVERIFY(parsed.blockAtOffset(model.blocks().at(1).endOffset - 1) == &model.blocks().at(1));
    QVERIFY(parsed.blockAtOffset(model.blocks().at(1).endOffset) == nullptr);
}

void TestIr::bomHandling()
{
    const QChar bom(0xFEFF);
    const QString md = bom + QStringLiteral("# 标题\n\n段落 😀\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(result.blocks.size(), 2);
    QCOMPARE(result.blocks.at(0).kind, SourceBlockKind::Heading);
    QCOMPARE(result.blocks.at(0).startLine, 0);
    QCOMPARE(result.blocks.at(0).startOffset, 1);
    QCOMPARE(result.blocks.at(0).slice(md), QStringLiteral("# 标题"));
    QCOMPARE(result.blocks.at(1).slice(md), QStringLiteral("段落 😀"));
    QVERIFY(result.complete);
    verifyInvariants(md, result);
    QVERIFY(blockAtOffset(result, 0) == nullptr); // BOM 属于首部间隔
    QVERIFY(blockAtOffset(result, 1) == &result.blocks.at(0));

    QString out;
    QVERIFY(replaceBlock(md, result.blocks.at(0), QStringLiteral("# 新标题"), &out));
    QCOMPARE(out, bom + QStringLiteral("# 新标题\n\n段落 😀\n"));
    QCOMPARE(out.at(0), bom);
    QVERIFY(replaceBlock(md, result.blocks.at(1), QStringLiteral("新段落"), &out));
    QCOMPARE(out, bom + QStringLiteral("# 标题\n\n新段落\n"));

    const QString fm = bom + QStringLiteral("---\ntitle: x\n---\npara\n");
    const BlockParseResult fmResult = parseBlocks(fm);
    QCOMPARE(kindListString(fmResult.blocks), QStringLiteral("Front Matter,段落"));
    QCOMPARE(fmResult.blocks.at(0).startOffset, 1);
    QCOMPARE(fmResult.blocks.at(0).slice(fm), QStringLiteral("---\ntitle: x\n---"));
    QVERIFY(fmResult.complete);
    verifyInvariants(fm, fmResult);
    QVERIFY(replaceBlock(fm, fmResult.blocks.at(0), QStringLiteral("---\na: 1\n---"), &out));
    QCOMPARE(out, bom + QStringLiteral("---\na: 1\n---\npara\n"));
    QCOMPARE(out.at(0), bom);
}

void TestIr::crlfAndMixedLineEndings()
{
    const QString md = QStringLiteral(
        "# A\r\n"
        "\r\n"
        "para\r\n"
        "line2\r\n"
        "\r\n"
        "- a\r\n"
        "- b\r\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(kindListString(result.blocks), QStringLiteral("标题,段落,列表"));
    QCOMPARE(result.blocks.at(0).slice(md), QStringLiteral("# A"));
    QCOMPARE(result.blocks.at(1).startLine, 2);
    QCOMPARE(result.blocks.at(1).endLine, 3);
    QCOMPARE(result.blocks.at(1).slice(md), QStringLiteral("para\r\nline2"));
    QCOMPARE(result.blocks.at(1).startOffset, md.indexOf(QStringLiteral("para")));
    QCOMPARE(result.blocks.at(1).endOffset,
             md.indexOf(QStringLiteral("line2")) + QStringLiteral("line2").size());
    QCOMPARE(result.blocks.at(2).slice(md), QStringLiteral("- a\r\n- b"));
    QVERIFY(result.complete);
    verifyInvariants(md, result);

    // 仅替换目标块：块外 CRLF 原样保留。
    QString out;
    QVERIFY(replaceBlock(md, result.blocks.at(1), QStringLiteral("新段"), &out));
    QCOMPARE(out, QStringLiteral("# A\r\n\r\n新段\r\n\r\n- a\r\n- b\r\n"));
    QVERIFY(replaceBlock(md, result.blocks.at(0), QStringLiteral("# B"), &out));
    QCOMPARE(out, QStringLiteral("# B\r\n\r\npara\r\nline2\r\n\r\n- a\r\n- b\r\n"));
    QVERIFY(replaceBlock(md, result.blocks.at(2), QStringLiteral("- c"), &out));
    QCOMPARE(out, QStringLiteral("# A\r\n\r\npara\r\nline2\r\n\r\n- c\r\n"));

    // 混合换行：内部换行原样保留在段落切片中。
    const QString mixed = QStringLiteral("a\r\nb\nc\r");
    const BlockParseResult mixedResult = parseBlocks(mixed);
    QCOMPARE(mixedResult.blocks.size(), 1);
    QCOMPARE(mixedResult.blocks.at(0).kind, SourceBlockKind::Paragraph);
    QCOMPARE(mixedResult.blocks.at(0).slice(mixed), QStringLiteral("a\r\nb\nc"));
    QCOMPARE(mixedResult.blocks.at(0).endOffset, mixed.size() - 1);
    verifyInvariants(mixed, mixedResult);

    // 单独 CR 作为行终止符。
    const QString loneCr = QStringLiteral("a\r\rb\r");
    const BlockParseResult loneResult = parseBlocks(loneCr);
    QCOMPARE(loneResult.blocks.size(), 2);
    QCOMPARE(loneResult.blocks.at(0).slice(loneCr), QStringLiteral("a"));
    QCOMPARE(loneResult.blocks.at(1).slice(loneCr), QStringLiteral("b"));
    QVERIFY(loneResult.complete);
    verifyInvariants(loneCr, loneResult);
}

void TestIr::unicodeAndEmojiOffsets()
{
    const QString emoji = QString::fromUtf8("😀");
    const QString family = QString::fromUtf8("👨‍👩‍👧‍👦");
    const QString md = QStringLiteral("# ") + emoji + QStringLiteral("标题\n\n段落") + family + QStringLiteral("\n");
    const BlockParseResult result = parseBlocks(md);
    QCOMPARE(result.blocks.size(), 2);
    QCOMPARE(result.blocks.at(0).kind, SourceBlockKind::Heading);
    QCOMPARE(result.blocks.at(0).slice(md), QStringLiteral("# ") + emoji + QStringLiteral("标题"));
    QCOMPARE(result.blocks.at(0).startOffset, 0);
    QCOMPARE(result.blocks.at(0).endOffset, QStringLiteral("# ").size() + emoji.size()
                                          + QStringLiteral("标题").size());
    QCOMPARE(result.blocks.at(1).slice(md), QStringLiteral("段落") + family);
    QCOMPARE(result.blocks.at(1).startOffset, md.indexOf(QStringLiteral("段落")));
    QCOMPARE(result.blocks.at(1).endOffset, md.size() - 1);
    verifyInvariants(md, result);

    QString out;
    QVERIFY(replaceBlock(md, result.blocks.at(1), QStringLiteral("新") + emoji, &out));
    QCOMPARE(out, QStringLiteral("# ") + emoji + QStringLiteral("标题\n\n新") + emoji + QStringLiteral("\n"));

    // 代理对内部偏移：两个 UTF-16 码元均命中同一块，换行偏移落空。
    const QString pairDoc = emoji + QStringLiteral("\n");
    const BlockParseResult pairResult = parseBlocks(pairDoc);
    QCOMPARE(pairResult.blocks.size(), 1);
    QCOMPARE(pairResult.blocks.at(0).slice(pairDoc), emoji);
    QCOMPARE(pairResult.blocks.at(0).endOffset, emoji.size());
    QVERIFY(blockAtOffset(pairResult, 0) == &pairResult.blocks.at(0));
    QVERIFY(blockAtOffset(pairResult, 1) == &pairResult.blocks.at(0));
    QVERIFY(blockAtOffset(pairResult, emoji.size()) == nullptr);
    QString pairOut;
    QVERIFY(replaceBlock(pairDoc, pairResult.blocks.at(0), emoji + emoji, &pairOut));
    QCOMPARE(pairOut, emoji + emoji + QStringLiteral("\n"));
}

void TestIr::kindSupportAndLabels()
{
    const QVector<SourceBlockKind> supported{
        SourceBlockKind::FrontMatter,
        SourceBlockKind::Heading,
        SourceBlockKind::Paragraph,
        SourceBlockKind::List,
        SourceBlockKind::BlockQuote,
        SourceBlockKind::FencedCode,
        SourceBlockKind::Table,
        SourceBlockKind::MathBlock,
        SourceBlockKind::ThematicBreak,
        SourceBlockKind::FootnoteDefinition,
    };
    const QVector<SourceBlockKind> unsupported{
        SourceBlockKind::HtmlBlock,
        SourceBlockKind::LinkRefDefinition,
        SourceBlockKind::Other,
    };
    for (SourceBlockKind kind : supported) {
        QVERIFY(isSupportedForInlineEdit(kind));
        QVERIFY(SourceBlockModel::isSupportedForInlineEdit(kind));
        const QString label = sourceBlockKindLabel(kind);
        QVERIFY(!label.isEmpty());
        QCOMPARE(label, SourceBlockModel::kindLabel(kind));
    }
    for (SourceBlockKind kind : unsupported) {
        QVERIFY(!isSupportedForInlineEdit(kind));
        QVERIFY(!SourceBlockModel::isSupportedForInlineEdit(kind));
        QVERIFY(!sourceBlockKindLabel(kind).isEmpty());
    }
    QCOMPARE(sourceBlockKindLabel(SourceBlockKind::Heading), QStringLiteral("标题"));
    QCOMPARE(sourceBlockKindLabel(SourceBlockKind::FrontMatter), QStringLiteral("Front Matter"));
    QCOMPARE(sourceBlockKindLabel(SourceBlockKind::FootnoteDefinition), QStringLiteral("脚注"));
    QCOMPARE(sourceBlockKindLabel(SourceBlockKind::ThematicBreak), QStringLiteral("分隔线"));
    QCOMPARE(kInlineEditMaxChars, 64 * 1024);

    // 64K 边界：恰好 65536 字符可编辑，超过 1 字符触发降级提示。
    const QString exact(kInlineEditMaxChars, QLatin1Char('a'));
    const BlockParseResult exactResult = parseBlocks(exact);
    QVERIFY(exactResult.complete);
    QVERIFY(exactResult.warning.isEmpty());
    const QString over = exact + QStringLiteral("a");
    const BlockParseResult overResult = parseBlocks(over);
    QVERIFY(!overResult.complete);
    QVERIFY(overResult.warning.contains(QStringLiteral("64K")));
    QCOMPARE(overResult.blocks.size(), 1);
}

void TestIr::randomizedInvariantSamples()
{
    const QStringList snippets{
        QStringLiteral("# 标题\n"),
        QStringLiteral("## 小标题 ##\n"),
        QStringLiteral("段落内容 😀\n第二行  \n"),
        QStringLiteral("- 项1\n- 项2\n"),
        QStringLiteral("- 项\n  - 嵌套\n    续行\n"),
        QStringLiteral("> 引用\n> 续行\n"),
        QStringLiteral("```cpp\nint x = 1;\n```\n"),
        QStringLiteral("~~~\ntext\n~~~\n"),
        QStringLiteral("$$\nx = 1\n$$\n"),
        QStringLiteral("| a | b |\n| --- | --- |\n| 1 | 2 |\n"),
        QStringLiteral("---\n"),
        QStringLiteral("***\n"),
        QStringLiteral("[^1]: 脚注\n    续行\n"),
        QStringLiteral("<div>html</div>\n"),
        QStringLiteral("[ref]: https://example.com\n"),
        QStringLiteral("    indented code\n"),
        QStringLiteral("标题\n===\n"),
        QStringLiteral("段落文字 $x$ 与 `code`\n"),
    };
    const QStringList separators{
        QString(),
        QStringLiteral("\n"),
        QStringLiteral("\n\n"),
        QStringLiteral("\r\n"),
        QStringLiteral("\n\n\n"),
    };
    QRandomGenerator rng(20261217u);
    for (int round = 0; round < 60; ++round) {
        const int count = 1 + static_cast<int>(rng.bounded(8u));
        QString md;
        for (int i = 0; i < count; ++i) {
            md += separators.at(static_cast<int>(rng.bounded(static_cast<quint32>(separators.size()))));
            md += snippets.at(static_cast<int>(rng.bounded(static_cast<quint32>(snippets.size()))));
        }
        const BlockParseResult result = parseBlocks(md);
        verifyInvariants(md, result);

        // 每个块做幂等替换与最小范围替换校验。
        for (const SourceBlock& block : result.blocks) {
            QString same;
            QVERIFY(replaceBlock(md, block, block.slice(md), &same));
            QCOMPARE(same, md);
            QString replaced;
            const QString marker = QStringLiteral("随机替换😀");
            QVERIFY(replaceBlock(md, block, marker, &replaced));
            QCOMPARE(replaced, md.left(block.startOffset) + marker + md.mid(block.endOffset));
        }

        // blockAtLine / blockAtOffset 与线性扫描一致。
        const QVector<LogicalLine> lines = testLines(md);
        for (int line = 0; line < lines.size(); ++line) {
            const SourceBlock* hit = blockAtLine(result, line);
            int expected = -1;
            for (int i = 0; i < result.blocks.size(); ++i) {
                if (result.blocks.at(i).containsLine(line)) {
                    expected = i;
                    break;
                }
            }
            QCOMPARE(hit ? hit->index : -1, expected);
        }
        for (int offset = 0; offset <= md.size(); ++offset) {
            const SourceBlock* hit = blockAtOffset(result, offset);
            int expected = -1;
            for (int i = 0; i < result.blocks.size(); ++i) {
                if (result.blocks.at(i).containsOffset(offset)) {
                    expected = i;
                    break;
                }
            }
            QCOMPARE(hit ? hit->index : -1, expected);
        }
    }
}

void TestIr::largeDocumentPerformance()
{
    QString chunk = QStringLiteral(
        "# 章节标题\n"
        "\n"
        "这是一段用于性能测试的中文段落内容，包含 **粗体**、`行内代码`、emoji 😀 与链接 [示例](https://example.com)。\n"
        "第二行续写，用于验证段落与换行扫描的线性复杂度。\n"
        "\n"
        "- 列表项一\n"
        "  - 嵌套项\n"
        "- [x] 任务项\n"
        "\n"
        "> 引用块内容\n"
        "> 第二行\n"
        "\n"
        "```cpp\n"
        "int value = 42;\n"
        "```\n"
        "\n"
        "| 列一 | 列二 |\n"
        "| --- | --- |\n"
        "| 数据 | 内容 |\n"
        "\n"
        "$$\n"
        "x^2 + y^2 = z^2\n"
        "$$\n"
        "\n"
        "---\n"
        "\n");
    // 约 100KB 与约 60 万字符文档。
    QString doc100k;
    while (doc100k.size() < 100 * 1024) {
        doc100k += chunk;
    }
    QString doc600k;
    while (doc600k.size() < 600 * 1000) {
        doc600k += chunk;
    }

    QElapsedTimer timer;
    timer.start();
    const BlockParseResult result100k = parseBlocks(doc100k);
    const qint64 ns100k = timer.nsecsElapsed();

    timer.restart();
    const BlockParseResult result600k = parseBlocks(doc600k);
    const qint64 ns600k = timer.nsecsElapsed();

    const double ms100k = static_cast<double>(ns100k) / 1.0e6;
    const double ms600k = static_cast<double>(ns600k) / 1.0e6;
    qInfo().noquote() << QStringLiteral("parseBlocks 100KB: %1 ms, %2 blocks; 600K chars: %3 ms, %4 blocks")
                             .arg(ms100k, 0, 'f', 2)
                             .arg(result100k.blocks.size())
                             .arg(ms600k, 0, 'f', 2)
                             .arg(result600k.blocks.size());

    QVERIFY(!result100k.blocks.isEmpty());
    QVERIFY(!result600k.blocks.isEmpty());
    QVERIFY2(ms100k < 200.0, qPrintable(QStringLiteral("100KB 解析过慢: %1 ms").arg(ms100k)));
    QVERIFY2(ms600k < 200.0, qPrintable(QStringLiteral("600K 字符解析过慢: %1 ms").arg(ms600k)));
    QVERIFY(!result100k.complete);
    QVERIFY(result100k.warning.contains(QStringLiteral("64K")));
    QVERIFY(!result600k.complete);

    // 大文档关键不变量快速核对（有序、不重叠、覆盖与还原）。
    verifyInvariants(doc100k, result100k);

    // 大文档上一块替换仍只改目标区间。
    const SourceBlock& middle = result600k.blocks.at(result600k.blocks.size() / 2);
    QString replaced;
    QVERIFY(replaceBlock(doc600k, middle, QStringLiteral("替换"), &replaced));
    QCOMPARE(replaced.size(), doc600k.size() - (middle.endOffset - middle.startOffset)
                                 + QStringLiteral("替换").size());
    QVERIFY(replaced.startsWith(doc600k.left(middle.startOffset)));
    QVERIFY(replaced.endsWith(doc600k.mid(middle.endOffset)));
}

QTEST_APPLESS_MAIN(TestIr)
#include "test_ir.moc"
