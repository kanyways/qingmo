// QingMo - 核心路径微基准（Markdown 渲染 / 大纲提取 / 统计）
#include "core/markdownrenderer.h"
#include "core/textfile.h"

#include <QElapsedTimer>
#include <QTextStream>

using namespace qingmo;

namespace {

QString makeSyntheticDocument(int repeat)
{
    const QString unit = QStringLiteral(
        "## 章节标题 Section %1\n\n"
        "这是一段用于测试性能的中文与 English mixed 文本，包含 **粗体**、`inline code`、"
        "[链接](https://example.com) 以及 ~~删除线~~。\n\n"
        "- 列表项一\n- 列表项二\n- [x] 已完成任务\n- [ ] 未完成任务\n\n"
        "| 列 A | 列 B | 列 C |\n| --- | --- | --- |\n| 1 | 2 | 3 |\n| x | y | z |\n\n"
        "```cpp\nint main() {\n    return 0;\n}\n```\n\n"
        "> 引用块内容。\n\n");
    QString doc;
    doc.reserve(unit.size() * repeat);
    for (int i = 0; i < repeat; ++i) {
        doc += unit.arg(i);
    }
    return doc;
}

double msPer(QElapsedTimer& t, int iterations, double* mbPerSec, double mb)
{
    const double ms = static_cast<double>(t.nsecsElapsed()) / 1e6 / iterations;
    if (mbPerSec) {
        *mbPerSec = (mb / (ms / 1000.0));
    }
    return ms;
}

} // namespace

int main()
{
    QTextStream out(stdout);
    const int repeat = 2000;
    const QString doc = makeSyntheticDocument(repeat);
    const double mb = doc.toUtf8().size() / (1024.0 * 1024.0);
    const int iterations = 5;

    out << QStringLiteral("合成文档：%1 MB（%2 个章节）\n").arg(mb, 0, 'f', 2).arg(repeat);

    double mbps = 0;
    QElapsedTimer timer;
    timer.start();
    QString html;
    for (int i = 0; i < iterations; ++i) {
        html = renderMarkdownToHtml(doc);
    }
    double ms = msPer(timer, iterations, &mbps, mb);
    out << QStringLiteral("Markdown -> HTML：%1 ms / 次，%2 MB/s（输出 %3 MB）\n")
               .arg(ms, 0, 'f', 1)
               .arg(mbps, 0, 'f', 1)
               .arg(html.size() / (1024.0 * 1024.0), 0, 'f', 2);

    timer.restart();
    int headings = 0;
    for (int i = 0; i < iterations; ++i) {
        headings = extractHeadings(doc).size();
    }
    ms = msPer(timer, iterations, &mbps, mb);
    out << QStringLiteral("提取大纲：%1 ms / 次，%2 MB/s（%3 个标题）\n")
               .arg(ms, 0, 'f', 1)
               .arg(mbps, 0, 'f', 1)
               .arg(headings);

    timer.restart();
    Stats st;
    for (int i = 0; i < iterations; ++i) {
        st = computeStats(doc);
    }
    ms = msPer(timer, iterations, &mbps, mb);
    out << QStringLiteral("字数统计：%1 ms / 次，%2 MB/s（%3 字）\n")
               .arg(ms, 0, 'f', 1)
               .arg(mbps, 0, 'f', 1)
               .arg(st.words);
    return 0;
}
