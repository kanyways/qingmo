// QingMo - Mermaid 离线图表渲染测试
#include "diagram/mermaidrenderer.h"

#include <QColor>
#include <QDate>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QRegularExpression>
#include <QSet>
#include <QtTest>

#include <cmath>
#include <utility>

using namespace qingmo;

namespace qingmo {
namespace detail {
QString mermaidLayoutAudit(const QString& source, const MermaidStyle& style);
}
}

namespace {

/** 统计与背景色差异明显的像素数量，用于确认图像不是全空白。 */
int nonBackgroundPixels(const QImage& img, const QColor& bg, int tolerance = 10)
{
    if (img.isNull())
        return 0;
    const QRgb bgRgb = bg.rgb();
    const int br = qRed(bgRgb);
    const int bgc = qGreen(bgRgb);
    const int bb = qBlue(bgRgb);
    int count = 0;
    for (int y = 0; y < img.height(); y += 2) {
        for (int x = 0; x < img.width(); x += 2) {
            const QRgb px = img.pixel(x, y);
            if (qAbs(qRed(px) - br) > tolerance || qAbs(qGreen(px) - bgc) > tolerance
                || qAbs(qBlue(px) - bb) > tolerance)
                ++count;
        }
    }
    return count;
}

/** 统计图像中不同的主要颜色数量（抽样），用于确认饼图多扇区配色。 */
int distinctColors(const QImage& img)
{
    QSet<QRgb> colors;
    for (int y = 0; y < img.height(); y += 3) {
        for (int x = 0; x < img.width(); x += 3) {
            const QColor c = img.pixelColor(x, y);
            colors.insert(qRgb(c.red() / 16 * 16, c.green() / 16 * 16, c.blue() / 16 * 16));
        }
    }
    return colors.size();
}

int countPixelsNear(const QImage& img, const QColor& target, const QRect& region, int tolerance = 8)
{
    if (img.isNull())
        return 0;
    const QRect r = region.intersected(img.rect());
    int count = 0;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            const QRgb px = img.pixel(x, y);
            if (qAbs(qRed(px) - target.red()) <= tolerance
                && qAbs(qGreen(px) - target.green()) <= tolerance
                && qAbs(qBlue(px) - target.blue()) <= tolerance)
                ++count;
        }
    }
    return count;
}

QString auditField(const QString& audit, const QString& key)
{
    const QRegularExpression re(QStringLiteral("(?:^|;)")
                                + QRegularExpression::escape(key)
                                + QStringLiteral("=([^;]*)"));
    const QRegularExpressionMatch m = re.match(audit);
    return m.hasMatch() ? m.captured(1) : QString();
}

int auditInt(const QString& audit, const QString& key)
{
    return auditField(audit, key).toInt();
}

/** 基于当前平台字体度量估算流程图 fig1 的直接布局宽度上限，用于捕获超长右侧绕行回归。 */
qreal fig1DirectWidthLimit(const MermaidStyle& natural)
{
    QFont font;
    if (!natural.fontFamily.trimmed().isEmpty()) {
        font.setFamily(natural.fontFamily.trimmed());
    }
    font.setPixelSize(natural.fontSizePx);
    const QFontMetricsF fm(font);
    auto singleLineW = [&fm](const QString& text) {
        const qreal full = fm.horizontalAdvance(text);
        if (full <= 300.0) {
            return full;
        }
        // 超过 300px 软上限时会折成两行，以较大的半行宽度估算（并留少量余量避免低估）。
        return qMax(fm.horizontalAdvance(text.left(text.size() / 2)),
                    fm.horizontalAdvance(text.mid(text.size() / 2))) + 16.0;
    };
    const qreal lineG = qMax(fm.horizontalAdvance(QStringLiteral("充值治理 type=1/2")),
                             fm.horizontalAdvance(QStringLiteral("F6 滚动补数")));
    const qreal lineI = singleLineW(QStringLiteral("ds_operate_consume_monitor"));
    const qreal lineJ = singleLineW(QStringLiteral("ds_operate_service_monitor"));
    // 最宽层 G/I/J：节点宽 = 文本宽 + 2*7.5 内边距，同层间距 crossGap=50，画布左右 margin=28。
    // 直连曲线本身约占节点带宽的 1.2 倍（本机实测 872 / (723.4+56) ≈ 1.12），
    // 给 18% 比例余量兼容平台字体度量差异；若出现超长右侧绕行会显著超过该上限。
    const qreal layerBand = (lineG + 15.0) + (lineI + 15.0) + (lineJ + 15.0) + 2.0 * 50.0;
    return (layerBand + 2.0 * 28.0) * 1.18;
}

MermaidStyle darkStyle()
{
    MermaidStyle s;
    s.background = QColor("#0F1117");
    s.text = QColor("#E6EDF3");
    s.muted = QColor("#8B949E");
    s.accent = QColor("#58A6FF");
    s.border = QColor("#30363D");
    return s;
}

/** WCAG 2.x 相对亮度。 */
qreal relativeLuminance(const QColor& c)
{
    auto linear = [](qreal v) {
        return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF())
        + 0.0722 * linear(c.blueF());
}

/** WCAG 2.x 对比度比值（1.0 ~ 21.0）。 */
qreal contrastRatio(const QColor& a, const QColor& b)
{
    qreal la = relativeLuminance(a);
    qreal lb = relativeLuminance(b);
    if (la < lb)
        std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

/** 与渲染器 mixColor 相同语义的颜色混合，用于校验派生填充色。 */
QColor mixColorsForTest(const QColor& a, const QColor& b, qreal t)
{
    const qreal inv = 1.0 - t;
    return QColor::fromRgbF(a.redF() * inv + b.redF() * t,
                            a.greenF() * inv + b.greenF() * t,
                            a.blueF() * inv + b.blueF() * t);
}

/** 与渲染器 seqRoleAccent 相同算法，用于校验角色强调色条。 */
QColor roleAccentForTest(const MermaidPalette& pal, int index)
{
    const QColor base = pal.nodeBorder;
    static const qreal hueOffsets[] = {0.0, 0.055, -0.05, 0.10, -0.09, 0.15, -0.14, 0.20};
    qreal h = base.hueF();
    if (h < 0.0)
        h = 0.67;
    const qreal s = base.saturationF() > 0.01 ? base.saturationF() : 0.70;
    const qreal l = base.lightnessF() > 0.01 ? base.lightnessF() : 0.55;
    h = std::fmod(h + hueOffsets[index % 8] + 1.0, 1.0);
    return QColor::fromHslF(h, qBound<qreal>(0.35, s, 0.90), qBound<qreal>(0.32, l, 0.78));
}

/** 调色板全部非透明颜色字段，用于校验 accent 不进入图表色板。 */
QVector<QColor> paletteColors(const MermaidPalette& p)
{
    return QVector<QColor>()
           << p.background << p.text << p.mutedText << p.nodeFill << p.nodeBorder
           << p.diamondFill << p.diamondBorder << p.diamondText << p.line << p.arrow
           << p.edgeLabelFill << p.edgeLabelBorder << p.edgeLabelText << p.noteFill
           << p.noteBorder << p.noteText << p.frameBorder << p.frameTagFill
           << p.frameTagBorder << p.frameText << p.lifeline << p.actorFill
           << p.actorBorder << p.actorText << p.subgraphFill << p.subgraphBorder
           << p.subgraphTitle << p.classFill << p.classHeader << p.classSeparator
           << p.highlight << p.error;
}

void verifyNonEmpty(const MermaidResult& res, int minWidth, int minHeight)
{
    QVERIFY2(res.ok, qPrintable(res.error));
    QVERIFY2(!res.image.isNull(), "image 不应为空");
    QVERIFY(res.image.width() >= minWidth);
    QVERIFY(res.image.height() >= minHeight);
}

} // namespace

class TestDiagrams : public QObject
{
    Q_OBJECT

private slots:
    void supportedTypes();
    void flowchartTdRich();
    void flowchartLr();
    void flowchartLongLabelAndDirections();
    void sequenceDiagramRich();
    void stateDiagramV2();
    void classDiagramRich();
    void pieChart();
    void errorsAndUnsupported();
    void darkStyleAndMaxWidth();
    void scaleTwo();
    void smartWrappingAndRealSamples();
    void mermaidThemePalette();
    void mermaidPaletteSchemaAndContrast();
    void flowParallelEdgesAndLabelAvoidance();
    void flowCrossLayerEdgeAndStateAvoidance();
    void flowDiamondComponentAndOrthogonalRouting();
    void sequenceBottomBoxesAndNestedBlocks();
    void sequenceModernCardsAndWrapping();
    void sequenceActivationsAndBalancedLabels();
    void sequenceNotesTitleAutonumberAndNested();
    void sequenceRealDocumentFourFigures();
    void ganttBasicAndErrors();
    void ganttComplex();
    void erDiagramBasicAndErrors();
    void erDiagramComplex();
    void journeyBasicAndErrors();
    void journeyComplex();
    void gitGraphBasicAndErrors();
    void gitGraphComplex();
    void mindmapBasicAndErrors();
    void mindmapComplex();
    void examplesDocumentAllDiagrams();
};

void TestDiagrams::supportedTypes()
{
    const QStringList expected = QStringList()
        << QStringLiteral("flowchart") << QStringLiteral("graph")
        << QStringLiteral("sequenceDiagram") << QStringLiteral("stateDiagram")
        << QStringLiteral("classDiagram") << QStringLiteral("pie")
        << QStringLiteral("gantt") << QStringLiteral("erDiagram")
        << QStringLiteral("journey") << QStringLiteral("gitGraph")
        << QStringLiteral("mindmap");
    QCOMPARE(supportedMermaidTypes(), expected);
}

void TestDiagrams::flowchartTdRich()
{
    const QString src = QStringLiteral(R"(flowchart TD
    %% 注释行应被忽略
    A[开始节点] --> B(检查输入)
    B --> C{是否有效?}
    C -->|是| D([完成])
    C -->|否| E>异常处理]
    D --> F((圆形节点))
    F --> G["带\"引号\"和<br/>换行<br>的长标签，用于测试自动换行以及中英文混排 mixed label text"]
    G --> H
    H --> A
    C -.->|虚线| H
    B ==>|加粗| G
    B --- D
    B -- 带标签实线 --> H
    B == 带标签粗线 ==> H
    A --> A
    A & B --> C
    subgraph sg1 [核心流程]
      B --> C
      subgraph inner [子流程]
        C --> D
      end
    end
    classDef red fill:#f00
    class A red
    click A "http://example.com"
    linkStyle 0 stroke:#f00
    style A fill:#fff
    direction LR
)");
    const MermaidStyle style;
    const MermaidResult res = renderMermaid(src, style);
    verifyNonEmpty(res, 120, 120);
    QVERIFY(res.image.format() == QImage::Format_ARGB32_Premultiplied);
    QVERIFY(res.image.width() <= int(style.maxWidth));
    QVERIFY2(nonBackgroundPixels(res.image, style.background) > 800,
             "流程图画布应包含可见图形与文字像素");
}

void TestDiagrams::flowchartLr()
{
    const QString src = QStringLiteral(
        "graph LR\n"
        "  A[开始] --> B[处理] --> C[结束]\n");
    const MermaidResult res = renderMermaid(src);
    verifyNonEmpty(res, 120, 60);
    QVERIFY2(res.image.width() > res.image.height(),
             "LR 流程图应横向展开，宽大于高");
    QVERIFY(nonBackgroundPixels(res.image, MermaidStyle().background) > 300);
}

void TestDiagrams::flowchartLongLabelAndDirections()
{
    const QString src = QStringLiteral(
        "flowchart LR\n"
        "  A[这是一段特别特别长的中文节点标签用于确认节点宽度限制和自动换行功能是否正常工作] --> B[下一个节点]\n"
        "  B -. 虚线标签 .-> C[目标]\n"
        "  B == 粗线标签 ==> C\n");
    const MermaidStyle style;
    const MermaidResult res = renderMermaid(src, style);
    verifyNonEmpty(res, 120, 60);
    QVERIFY(res.image.width() <= int(style.maxWidth));
    QVERIFY(nonBackgroundPixels(res.image, style.background) > 500);

    // 各方向与旧版 graph 语法容错
    for (const QString& dir : {QStringLiteral("TD"), QStringLiteral("TB"),
                               QStringLiteral("RL"), QStringLiteral("BT")}) {
        const QString s = QStringLiteral("flowchart %1\n A[甲] --> B[乙]\n").arg(dir);
        const MermaidResult r = renderMermaid(s);
        QVERIFY2(r.ok, qPrintable(dir + QStringLiteral(": ") + r.error));
        QVERIFY(!r.image.isNull());
        QVERIFY(nonBackgroundPixels(r.image, style.background) > 100);
    }

    // 同一节点重复出现时复用首次标签，不产生空白节点
    const MermaidResult reuse = renderMermaid(QStringLiteral(
        "flowchart TD\n A[首次标签] --> B[第二]\n A --> C[第三]\n"));
    verifyNonEmpty(reuse, 80, 80);

    // 字面量 \n 换行、含空格的子图标题、分号连接的语句
    const MermaidResult escaped = renderMermaid(QStringLiteral(
        "flowchart TD; A[\"第一行\\n第二行\"] --> B[结束]\n"
        "subgraph 我的 子图标题\n"
        "  A --> B\n"
        "end\n"));
    verifyNonEmpty(escaped, 100, 80);
    QVERIFY(nonBackgroundPixels(escaped.image, style.background) > 300);
}

void TestDiagrams::sequenceDiagramRich()
{
    const QString shortSrc = QStringLiteral(
        "sequenceDiagram\n"
        "  A->>B: 你好\n");
    const MermaidResult shortRes = renderMermaid(shortSrc);
    verifyNonEmpty(shortRes, 100, 80);

    const QString src = QStringLiteral(R"(sequenceDiagram
    autonumber
    participant A as Alice
    actor U as 用户
    participant B
    U->>A: 你好
    A-->>U: 回复消息
    A->B: 实线无箭头
    A-->B: 虚线无箭头
    A-xB: 叉号消息
    A-)B: 异步消息
    A->>A: 自消息
    Note right of A: 右侧便签
    Note left of B: 左侧便签
    Note over A: 覆盖 A
    Note over A,B: 覆盖 A 和 B 的便签说明
    loop 重试循环
        A->>B: 请求
        alt 成功
            B-->>A: 结果
        else 失败
            B-->>A: 错误
        end
    end
    opt 可选步骤
        A->>B: ping
    end
    par 并行
        A->>B: one
    and 分支
        B->>A: two
    end
    rect rgb(200, 220, 255)
        A->>B: rect 消息
    end
    activate A
    deactivate A
)");
    const MermaidStyle style;
    const MermaidResult res = renderMermaid(src, style);
    verifyNonEmpty(res, 150, 200);
    QVERIFY2(res.image.height() > shortRes.image.height() * 2,
             "消息更多的时序图应显著更高");
    QVERIFY(res.image.width() <= int(style.maxWidth));
    QVERIFY(nonBackgroundPixels(res.image, style.background) > 1000);

    // 自动创建参与者与自消息
    const MermaidResult autoRes = renderMermaid(QStringLiteral(
        "sequenceDiagram\n"
        "  X->>Y: 第一条消息\n"
        "  Y-->>X: 第二条消息\n"
        "  X->>X: 自己\n"));
    verifyNonEmpty(autoRes, 100, 100);
}

void TestDiagrams::stateDiagramV2()
{
    const QString src = QStringLiteral(R"(stateDiagram-v2
    [*] --> Idle
    state "等待中" as Idle
    Idle --> Running: start
    Running --> Running: tick
    Running --> Done: finish
    Done --> [*]
    state Composite {
        Composite --> Child: inner
    }
    note right of Idle: 初始状态
    end note
)");
    const MermaidStyle style;
    const MermaidResult res = renderMermaid(src, style);
    verifyNonEmpty(res, 100, 120);
    QVERIFY(res.image.width() <= int(style.maxWidth));
    QVERIFY(nonBackgroundPixels(res.image, style.background) > 500);

    const MermaidResult plain = renderMermaid(QStringLiteral(
        "stateDiagram\n[*] --> A\nA --> [*]\n"));
    verifyNonEmpty(plain, 80, 80);
}

void TestDiagrams::classDiagramRich()
{
    const QString src = QStringLiteral(R"(classDiagram
    class Animal {
        <<abstract>>
        +String name
        +eat()
    }
    class Dog {
        +int age
        +bark()
    }
    class Collar {
        +String color
    }
    class Cat { +String color\n+meow() }
    Animal : +int age
    Animal <|-- Dog : 继承
    Dog *-- Collar : 组合
    Animal o-- Collar : 聚合
    Dog --> Animal : 依赖
    Animal -- Dog : 关联
    Dog ..> Collar : 使用
    class Owner {
        +String name
        -walk(Dog d)
    }
    Owner --> Dog
)");
    const MermaidStyle style;
    const MermaidResult res = renderMermaid(src, style);
    verifyNonEmpty(res, 150, 150);
    QVERIFY(res.image.width() <= int(style.maxWidth));
    QVERIFY(nonBackgroundPixels(res.image, style.background) > 1000);

    const MermaidResult minimal = renderMermaid(QStringLiteral(
        "classDiagram\n"
        "  A <|-- B\n"
        "  B *-- C : has\n"));
    verifyNonEmpty(minimal, 80, 80);
}

void TestDiagrams::pieChart()
{
    const QString src = QStringLiteral(R"(pie title 水果占比
    "苹果" : 40
    "香蕉" : 30
    "橙子" : 30
)");
    const MermaidStyle style;
    const MermaidResult res = renderMermaid(src, style);
    verifyNonEmpty(res, 150, 100);
    QVERIFY(res.image.width() <= int(style.maxWidth));
    QVERIFY(nonBackgroundPixels(res.image, style.background) > 1500);
    QVERIFY2(distinctColors(res.image) > 6, "饼图应包含多种可区分的扇区颜色");

    const MermaidResult withData = renderMermaid(QStringLiteral(
        "pie showData title 数量\n"
        "\"A\" : 1\n"
        "\"B\" : 2\n"));
    verifyNonEmpty(withData, 120, 80);

    const MermaidResult badNumber = renderMermaid(QStringLiteral(
        "pie\n  \"A\" : abc\n"));
    QVERIFY(!badNumber.ok);
    QVERIFY(!badNumber.error.isEmpty());
    QVERIFY(badNumber.image.isNull());

    const MermaidResult negative = renderMermaid(QStringLiteral(
        "pie\n  \"A\" : -3\n  \"B\" : 5\n"));
    QVERIFY(!negative.ok);
    QVERIFY(!negative.error.isEmpty());

    const MermaidResult zeroSum = renderMermaid(QStringLiteral(
        "pie\n  \"A\" : 0\n  \"B\" : 0\n"));
    QVERIFY(!zeroSum.ok);
    QVERIFY(!zeroSum.error.isEmpty());
    QVERIFY(zeroSum.error.contains(QStringLiteral("总和")));
}

void TestDiagrams::errorsAndUnsupported()
{
    const QStringList badSources = {
        QString(),
        QStringLiteral("   \n\t\n"),
        QStringLiteral("%% 只有注释\n%% 第二行注释\n"),
        QStringLiteral("unknownDiagram\nA --> B\n"),
        QStringLiteral("gantt\ntitle 项目计划\nsection 开发\n任务 :a1, bad-date, 3d\n"),
        QStringLiteral("erDiagram\nUSER ||-- ORDER\n"),
        QStringLiteral("journey\ntitle My day\nsection Go to work\nMake tea: abc: Me\n"),
        QStringLiteral("gitGraph\ncommit\nmerge missing-branch\n"),
        QStringLiteral("mindmap\n  root\n  second root\n")
    };
    for (const QString& src : badSources) {
        const MermaidResult res = renderMermaid(src);
        QVERIFY2(!res.ok, qPrintable(QStringLiteral("应失败: ") + src.left(30)));
        QVERIFY(!res.error.isEmpty());
        QVERIFY(res.image.isNull());
    }

    // 新图型已支持：只有声明/标题而没有有效数据时返回对应中文错误，而不是“暂不支持”。
    const MermaidResult gantt = renderMermaid(QStringLiteral("gantt\ntitle X\n"));
    QVERIFY(!gantt.ok);
    QVERIFY(gantt.error.contains(QStringLiteral("没有有效任务")));
    const MermaidResult erEmpty = renderMermaid(QStringLiteral("erDiagram\n"));
    QVERIFY(!erEmpty.ok);
    QVERIFY(erEmpty.error.contains(QStringLiteral("没有实体")));
    const MermaidResult journeyEmpty = renderMermaid(QStringLiteral("journey\ntitle X\n"));
    QVERIFY(!journeyEmpty.ok);
    QVERIFY(journeyEmpty.error.contains(QStringLiteral("没有有效任务")));
    const MermaidResult gitEmpty = renderMermaid(QStringLiteral("gitGraph\n"));
    QVERIFY(!gitEmpty.ok);
    QVERIFY(gitEmpty.error.contains(QStringLiteral("没有提交")));
    const MermaidResult mindEmpty = renderMermaid(QStringLiteral("mindmap\n"));
    QVERIFY(!mindEmpty.ok);
    QVERIFY(mindEmpty.error.contains(QStringLiteral("没有节点")));

    // 真正未知的类型仍保留“暂不支持”回退错误。
    const MermaidResult unsupported = renderMermaid(QStringLiteral("sankey-beta\nA,B,1\n"));
    QVERIFY(!unsupported.ok);
    QVERIFY(unsupported.error.contains(QStringLiteral("暂不支持的图表类型")));
    QVERIFY(unsupported.error.contains(QStringLiteral("sankey-beta")));

    // 只有类型声明而没有节点也应给出中文错误而不是崩溃
    const MermaidResult emptyFlow = renderMermaid(QStringLiteral("flowchart TD\n"));
    QVERIFY(!emptyFlow.ok);
    QVERIFY(!emptyFlow.error.isEmpty());
}

void TestDiagrams::darkStyleAndMaxWidth()
{
    const QString wideSrc = QStringLiteral(
        "flowchart LR\n"
        "  A[节点一] --> B[节点二] --> C[节点三] --> D[节点四] --> E[节点五] --> F[节点六] --> G[节点七]\n");

    const MermaidStyle light;
    const MermaidResult defaultLimited = renderMermaid(wideSrc, light);
    verifyNonEmpty(defaultLimited, 200, 60);
    QVERIFY2(defaultLimited.image.width() <= 760, "默认 maxWidth=760 应缩小超宽图表");

    MermaidStyle noLimit = light;
    noLimit.maxWidth = 0.0;
    const MermaidResult natural = renderMermaid(wideSrc, noLimit);
    verifyNonEmpty(natural, 200, 60);
    QVERIFY2(natural.image.width() > 760, "LR 长链在无限制模式下自然宽度应超过 760");
    QVERIFY(natural.image.height() > defaultLimited.image.height());

    MermaidStyle narrow = light;
    narrow.maxWidth = 320.0;
    const MermaidResult limited = renderMermaid(wideSrc, narrow);
    verifyNonEmpty(limited, 100, 20);
    QVERIFY2(limited.image.width() <= 320, "maxWidth 缩小后宽度不应超过限制");
    QVERIFY(limited.image.height() < natural.image.height());

    const MermaidStyle dark = darkStyle();
    const MermaidResult darkRes = renderMermaid(wideSrc, dark);
    verifyNonEmpty(darkRes, 100, 40);
    QVERIFY(darkRes.image.width() <= 760);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY2(nonBackgroundPixels(darkRes.image, dark.background) > 400,
             "深色主题下图形和文字应清晰可见");

    // 深色样式下其他类型也应能正常渲染并保持深色背景
    const MermaidResult darkSeq = renderMermaid(QStringLiteral(
        "sequenceDiagram\nA->>B: 深色消息\nNote over A,B: 便签\n"),
        dark);
    verifyNonEmpty(darkSeq, 100, 100);
    QCOMPARE(darkSeq.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkSeq.image, dark.background) > 200);
}

void TestDiagrams::scaleTwo()
{
    const QString src = QStringLiteral(
        "flowchart TD\n"
        "  A[开始] --> B{判断}\n"
        "  B -->|是| C[结束]\n"
        "  B -->|否| A\n");
    MermaidStyle baseStyle;
    baseStyle.maxWidth = 1200.0;
    const MermaidResult base = renderMermaid(src, baseStyle);
    verifyNonEmpty(base, 100, 100);

    MermaidStyle hiStyle = baseStyle;
    hiStyle.scale = 2.0;
    const MermaidResult hi = renderMermaid(src, hiStyle);
    verifyNonEmpty(hi, 200, 200);
    QCOMPARE(hi.image.width(), base.image.width() * 2);
    QCOMPARE(hi.image.height(), base.image.height() * 2);
    QVERIFY(hi.image.width() <= 1200);
    QVERIFY(hi.image.format() == QImage::Format_ARGB32_Premultiplied);
    QVERIFY(nonBackgroundPixels(hi.image, hiStyle.background) > 2000);

    const MermaidResult seqBase = renderMermaid(QStringLiteral(
        "sequenceDiagram\nA->>B: 消息\n"));
    MermaidStyle seqHiStyle;
    seqHiStyle.scale = 2.0;
    const MermaidResult seqHi = renderMermaid(QStringLiteral(
        "sequenceDiagram\nA->>B: 消息\n"), seqHiStyle);
    verifyNonEmpty(seqBase, 80, 80);
    verifyNonEmpty(seqHi, 160, 160);
    QCOMPARE(seqHi.image.width(), seqBase.image.width() * 2);
    QCOMPARE(seqHi.image.height(), seqBase.image.height() * 2);
}

void TestDiagrams::smartWrappingAndRealSamples()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;

    // 长标识符节点不应按字符硬切；单行节点高度约 92px
    const MermaidResult longId = renderMermaid(QStringLiteral(
        "flowchart TD\n  A[ds_pre_business_ext_monitor]\n"), natural);
    verifyNonEmpty(longId, 100, 60);
    QVERIFY2(longId.image.height() <= 100,
             "长标识符节点应保持单行，不应被按字符硬切");

    const MermaidResult mixed = renderMermaid(QStringLiteral(
        "flowchart TD\n"
        "  A[测试 mixed label 中英文混排 A 以及 ds_operate_consume_monitor 结尾] --> B[结束]\n"),
        natural);
    verifyNonEmpty(mixed, 100, 60);
    QVERIFY(nonBackgroundPixels(mixed.image, natural.background) > 400);

    // 真实文档《02-流程图》图 1：长标识符保持完整，H/I/J→K 不再远距离右侧绕行
    const QString fig1 = QStringLiteral(R"(flowchart TD
    A["充值/转款导入<br/>F1 金额校验"] --> B["资金流水/台账"]
    C["消耗月度汇总 type=4"] --> D["消耗治理 type=5"]
    E["服务费月度汇总 type=6"] --> F["服务费治理 type=7"]
    B --> G["充值治理 type=1/2<br/>F6 滚动补数"]
    G --> H["ds_pre_business_ext_monitor"]
    D --> I["ds_operate_consume_monitor"]
    F --> J["ds_operate_service_monitor"]
    H --> K["结算计划<br/>ds_fin_settlement_business"]
    I --> K
    J --> K
    K --> L["结算单<br/>ds_fin_settlement<br/>F3 原应结算"]
    L --> M["回款计划<br/>ds_fin_business_collection_plan<br/>F5 回款状态"]
)");
    const MermaidResult fig1Res = renderMermaid(fig1, natural);
    verifyNonEmpty(fig1Res, 200, 300);
    const qreal fig1Limit = fig1DirectWidthLimit(natural);
    QVERIFY2(fig1Res.image.width() <= fig1Limit,
             qPrintable(QStringLiteral("跨层边应走直接曲线，不应产生超长右侧绕行（width=%1, limit=%2）")
                            .arg(fig1Res.image.width())
                            .arg(fig1Limit)));
    QVERIFY(nonBackgroundPixels(fig1Res.image, natural.background) > 1500);

    // 真实文档《03-时序图》图 1：participant 名称智能换行、消息单行居中、
    // 嵌套 alt/else/loop/Note over、含空格与斜杠的显示名
    const QString seqSrc = QStringLiteral(R"(sequenceDiagram
    participant Q as Quartz
    participant T as DsOperateConsumeMonitorTask
    participant L as IDsDataGovernanceLogService
    participant MQ as ReceivableRabbitMQProducer
    participant C as DsReceivableCustomer
    participant CTX as ReceivableServiceContext
    participant M as Mapper/Doris
    participant J as Job 218
    Q->>T: autoInitDsOperateConsumeMonitor(2,'')
    T->>L: insertDsDataGovernanceLog(exec_state=1)
    alt exec_state=1
        T->>MQ: sendMessage(log)
        MQ-->>C: 消息
        Note over T,L: 覆盖 A 和 B 的便签
    else exec_state=2/3
        C->>C: 跳过
    end
    loop 每个日期
        T->>L: initDsPreBusinessExtMonitorVoDataByTransactionReport
        T->>M: 发送到 Mapper/Doris
        T->>J: 通知 Job 218
    end
)");
    const MermaidResult seqRes = renderMermaid(seqSrc, natural);
    verifyNonEmpty(seqRes, 300, 250);
    QVERIFY(seqRes.image.width() > 800);
    QVERIFY(nonBackgroundPixels(seqRes.image, natural.background) > 1500);
}

void TestDiagrams::mermaidThemePalette()
{
    const MermaidStyle lightStyle;
    const MermaidPalette light = mermaidPaletteFor(lightStyle);
    QVERIFY(!light.dark);
    QCOMPARE(light.background.rgb(), lightStyle.background.rgb());
    const MermaidResult flow = renderMermaid(QStringLiteral(
        "flowchart TD\n  A[开始] -->|标签| B[结束]\n"), lightStyle);
    verifyNonEmpty(flow, 100, 80);
    const QRect all = flow.image.rect();
    QCOMPARE(flow.image.pixelColor(0, 0).rgb(), lightStyle.background.rgb());
    QVERIFY2(countPixelsNear(flow.image, light.nodeFill, all, 6) > 200,
             qPrintable(QStringLiteral("浅色 Mermaid 节点填充应为 %1").arg(light.nodeFill.name())));
    QVERIFY2(countPixelsNear(flow.image, light.nodeBorder, all, 30) > 20,
             qPrintable(QStringLiteral("浅色 Mermaid 节点边框应为 %1").arg(light.nodeBorder.name())));
    QVERIFY2(countPixelsNear(flow.image, light.text, all, 12) > 30,
             qPrintable(QStringLiteral("浅色 Mermaid 文字/连线应为 %1").arg(light.text.name())));
    QVERIFY2(countPixelsNear(flow.image, light.edgeLabelFill, all, 6) > 80,
             qPrintable(QStringLiteral("边标签应使用 %1 小圆角底").arg(light.edgeLabelFill.name())));
    QCOMPARE(countPixelsNear(flow.image, lightStyle.accent, all, 6), 0);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidPalette darkPal = mermaidPaletteFor(dark);
    QVERIFY(darkPal.dark);
    QCOMPARE(darkPal.background.rgb(), dark.background.rgb());
    const MermaidResult darkRes = renderMermaid(QStringLiteral(
        "flowchart TD\n  A[开始] -->|标签| B[结束]\n"), dark);
    verifyNonEmpty(darkRes, 100, 80);
    const QRect darkRect = darkRes.image.rect();
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY2(countPixelsNear(darkRes.image, darkPal.nodeFill, darkRect, 8) > 200,
             "深色主题应使用协调的靛蓝节点填充");
    QVERIFY2(countPixelsNear(darkRes.image, darkPal.nodeBorder, darkRect, 32) > 20,
             "深色主题应使用协调的靛蓝边框");
    QVERIFY2(countPixelsNear(darkRes.image, darkPal.edgeLabelFill, darkRect, 8) > 50,
             "深色边标签底色应协调");
    QCOMPARE(countPixelsNear(darkRes.image, dark.accent, darkRect, 8), 0);

    const MermaidResult seq = renderMermaid(QStringLiteral(
        "sequenceDiagram\n  A->>B: hello\n  Note over A,B: 便签\n"));
    verifyNonEmpty(seq, 100, 100);
    QVERIFY2(countPixelsNear(seq.image, light.noteFill, seq.image.rect(), 6) > 80,
             "时序图便签应使用新靛蓝浅底");
    QVERIFY2(countPixelsNear(seq.image, light.noteBorder, seq.image.rect(), 26) > 10,
             "时序图便签应使用新靛蓝描边");
    QVERIFY2(countPixelsNear(seq.image, light.actorFill, seq.image.rect(), 2) > 300,
             "时序图参与者框应为白色填充");
    QVERIFY2(countPixelsNear(seq.image, light.actorBorder, seq.image.rect(), 12) > 100,
             "时序图参与者框应使用新中性描边");

    const MermaidResult darkSeq = renderMermaid(QStringLiteral(
        "sequenceDiagram\n  A->>B: hello\n  Note over A,B: 便签\n"), dark);
    verifyNonEmpty(darkSeq, 100, 100);
    QCOMPARE(darkSeq.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY2(countPixelsNear(darkSeq.image, darkPal.noteFill, darkSeq.image.rect(), 6) > 80,
             "深色便签应使用深蓝灰底");
    QVERIFY2(countPixelsNear(darkSeq.image, darkPal.noteBorder, darkSeq.image.rect(), 26) > 10,
             "深色便签应使用金色描边");
    QVERIFY2(countPixelsNear(darkSeq.image, darkPal.actorFill, darkSeq.image.rect(), 6) > 300,
             "深色参与者框应使用深色填充");
}

void TestDiagrams::mermaidPaletteSchemaAndContrast()
{
    // 方案 1「现代极简靛蓝」浅色字段锁定为单一事实源。
    const MermaidStyle lightStyle;
    const MermaidPalette light = mermaidPaletteFor(lightStyle);
    QVERIFY(!light.dark);
    QCOMPARE(light.background, QColor("#F9FAFC"));
    QCOMPARE(light.text, QColor("#1E1E2E"));
    QCOMPARE(light.mutedText, QColor("#5B6472"));
    QCOMPARE(light.nodeFill, QColor("#EEF2FF"));
    QCOMPARE(light.nodeBorder, QColor("#4F46E5"));
    QCOMPARE(light.diamondFill, QColor("#E0E7FF"));
    QCOMPARE(light.diamondBorder, QColor("#4F46E5"));
    QCOMPARE(light.diamondText, QColor("#1E1E2E"));
    QCOMPARE(light.line, QColor("#4B5563"));
    QCOMPARE(light.arrow, QColor("#4B5563"));
    QCOMPARE(light.edgeLabelFill, QColor("#EEEEF4"));
    QCOMPARE(light.edgeLabelBorder, QColor("#D6D6E5"));
    QCOMPARE(light.edgeLabelText, QColor("#1E1E2E"));
    QCOMPARE(light.noteFill, QColor("#EEF2FF"));
    QCOMPARE(light.noteBorder, QColor("#818CF8"));
    QCOMPARE(light.noteText, QColor("#312E81"));
    QCOMPARE(light.frameBorder, QColor("#A5B4FC"));
    QCOMPARE(light.frameTagFill, QColor("#EEF2FF"));
    QCOMPARE(light.frameTagBorder, QColor("#A5B4FC"));
    QCOMPARE(light.frameText, QColor("#3730A3"));
    QCOMPARE(light.lifeline, QColor("#C7CBD6"));
    QCOMPARE(light.actorFill, QColor("#FFFFFF"));
    QCOMPARE(light.actorBorder, QColor("#6B7280"));
    QCOMPARE(light.actorText, QColor("#1E1E2E"));
    QCOMPARE(light.subgraphFill, QColor("#F1F2FA"));
    QCOMPARE(light.subgraphBorder, QColor("#C7D2FE"));
    QCOMPARE(light.subgraphTitle, QColor("#3730A3"));
    QCOMPARE(light.classFill, QColor("#EEF2FF"));
    QCOMPARE(light.classHeader, QColor("#E0E7FF"));
    QCOMPARE(light.classSeparator, QColor("#4F46E5"));
    QCOMPARE(light.highlight, QColor("#4F46E5"));
    QCOMPARE(light.error, QColor("#E11D48"));

    // 深色字段锁定。
    MermaidStyle darkSpec;
    darkSpec.background = QColor("#0F1117");
    const MermaidPalette dark = mermaidPaletteFor(darkSpec);
    QVERIFY(dark.dark);
    QCOMPARE(dark.background, QColor("#0F1117"));
    QCOMPARE(dark.text, QColor("#E8E9F0"));
    QCOMPARE(dark.mutedText, QColor("#9CA3AF"));
    QCOMPARE(dark.nodeFill, QColor("#1E1F2A"));
    QCOMPARE(dark.nodeBorder, QColor("#818CF8"));
    QCOMPARE(dark.diamondFill, QColor("#252438"));
    QCOMPARE(dark.diamondBorder, QColor("#818CF8"));
    QCOMPARE(dark.diamondText, QColor("#E8E9F0"));
    QCOMPARE(dark.line, QColor("#9CA3AF"));
    QCOMPARE(dark.arrow, QColor("#C7CBD8"));
    QCOMPARE(dark.edgeLabelFill, QColor("#232536"));
    QCOMPARE(dark.edgeLabelBorder, QColor("#3F4156"));
    QCOMPARE(dark.edgeLabelText, QColor("#D1D5E8"));
    QCOMPARE(dark.noteFill, QColor("#26283A"));
    QCOMPARE(dark.noteBorder, QColor("#FBBF24"));
    QCOMPARE(dark.noteText, QColor("#FDE68A"));
    QCOMPARE(dark.frameBorder, QColor("#6366F1"));
    QCOMPARE(dark.frameTagFill, QColor("#262A40"));
    QCOMPARE(dark.frameTagBorder, QColor("#6366F1"));
    QCOMPARE(dark.frameText, QColor("#A5B4FC"));
    QCOMPARE(dark.lifeline, QColor("#3A3D52"));
    QCOMPARE(dark.actorFill, QColor("#1B1D28"));
    QCOMPARE(dark.actorBorder, QColor("#6B7280"));
    QCOMPARE(dark.actorText, QColor("#E8E9F0"));
    QCOMPARE(dark.subgraphFill, QColor("#1B1D2B"));
    QCOMPARE(dark.subgraphBorder, QColor("#4F46E5"));
    QCOMPARE(dark.subgraphTitle, QColor("#A5B4FC"));
    QCOMPARE(dark.classFill, QColor("#252438"));
    QCOMPARE(dark.classHeader, QColor("#2E2B44"));
    QCOMPARE(dark.classSeparator, QColor("#818CF8"));
    QCOMPARE(dark.highlight, QColor("#818CF8"));
    QCOMPARE(dark.error, QColor("#FB7185"));

    // WCAG 对比度：正文/边标签/菱形/便签 ≥ 4.5，边框与连线对画布 ≥ 3。
    for (const MermaidPalette& p : {light, dark}) {
        const QString mode = p.dark ? QStringLiteral("dark") : QStringLiteral("light");
        auto verifyRatio = [&](const QColor& fg, const QColor& bg, qreal minimum,
                               const QString& label) {
            const qreal ratio = contrastRatio(fg, bg);
            QVERIFY2(ratio + 1e-9 >= minimum,
                     qPrintable(QStringLiteral("%1 %2 对比度不足: %3 < %4")
                                    .arg(mode, label).arg(ratio, 0, 'f', 2)
                                    .arg(minimum, 0, 'f', 1)));
        };
        verifyRatio(p.text, p.nodeFill, 4.5, QStringLiteral("text/nodeFill"));
        verifyRatio(p.diamondText, p.diamondFill, 4.5, QStringLiteral("diamondText/diamondFill"));
        verifyRatio(p.edgeLabelText, p.edgeLabelFill, 4.5,
                    QStringLiteral("edgeLabelText/edgeLabelFill"));
        verifyRatio(p.noteText, p.noteFill, 4.5, QStringLiteral("noteText/noteFill"));
        verifyRatio(p.mutedText, p.background, 4.5, QStringLiteral("mutedText/background"));
        verifyRatio(p.frameText, p.background, 4.5, QStringLiteral("frameText/background"));
        verifyRatio(p.subgraphTitle, p.subgraphFill, 4.5,
                    QStringLiteral("subgraphTitle/subgraphFill"));
        verifyRatio(p.nodeBorder, p.background, 3.0, QStringLiteral("nodeBorder/background"));
        verifyRatio(p.line, p.background, 3.0, QStringLiteral("line/background"));
        verifyRatio(p.arrow, p.background, 3.0, QStringLiteral("arrow/background"));
        verifyRatio(p.actorBorder, p.actorFill, 3.0, QStringLiteral("actorBorder/actorFill"));
    }

    // accent 不进入图表色板（保持与应用强调色解耦）。
    for (const QColor& c : paletteColors(light))
        QVERIFY2(c != lightStyle.accent, "应用 accent 不应进入浅色图表色板");
    darkSpec.accent = QColor("#58A6FF");
    for (const QColor& c : paletteColors(dark))
        QVERIFY2(c != darkSpec.accent, "应用 accent 不应进入深色图表色板");

    // 无效背景回退到默认浅色画布。
    MermaidStyle invalid;
    invalid.background = QColor();
    const MermaidPalette fallback = mermaidPaletteFor(invalid);
    QVERIFY(!fallback.dark);
    QCOMPARE(fallback.background, QColor("#F9FAFC"));

    // 渲染关键色：画布纯色、矩形/菱形区分、边标签、子图底/虚线边框/标题。
    MermaidStyle natural = lightStyle;
    natural.maxWidth = 0.0;
    const MermaidResult flow = renderMermaid(QStringLiteral(
        "flowchart TD\n"
        "  subgraph 分组\n"
        "    A[开始] -->|进入| B{判断}\n"
        "  end\n"
        "  B --> C[结束]\n"), natural);
    verifyNonEmpty(flow, 120, 120);
    const QRect rect = flow.image.rect();
    QCOMPARE(flow.image.pixelColor(0, 0).rgb(), natural.background.rgb());
    QVERIFY2(countPixelsNear(flow.image, light.nodeFill, rect, 6) > 200,
             "普通节点应使用 nodeFill");
    QVERIFY2(countPixelsNear(flow.image, light.diamondFill, rect, 6) > 200,
             "菱形填充应与普通节点微区分");
    QVERIFY2(countPixelsNear(flow.image, light.diamondBorder, rect, 30) > 20,
             "菱形边框应使用 diamondBorder");
    QVERIFY2(countPixelsNear(flow.image, light.edgeLabelFill, rect, 6) > 80,
             "边标签底色应使用 edgeLabelFill");
    QVERIFY2(countPixelsNear(flow.image, light.subgraphFill, rect, 2) > 300,
             "子图应使用 subgraphFill");
    QVERIFY2(countPixelsNear(flow.image, light.subgraphBorder, rect, 20) > 20,
             "子图边框应使用 subgraphBorder 虚线");
    QVERIFY2(countPixelsNear(flow.image, light.subgraphTitle, rect, 20) > 20,
             "子图标题应使用 subgraphTitle");
}

void TestDiagrams::flowParallelEdgesAndLabelAvoidance()
{
    // 《02-流程图》图 2：E->F 两条平行边（2 成功 / 3 失败）应分 lane 且标签不重叠
    const QString fig2 = QStringLiteral(R"(flowchart TD
    A["Quartz 到点"] --> B["Task 插入 ds_data_governance_log<br/>exec_state=1"]
    B --> C["发送 MQ"]
    C --> D["DsReceivableCustomer 消费<br/>concurrency=5-10"]
    D --> E{"当前日志 exec_state?"}
    E -->|"2 成功"| F["跳过"]
    E -->|"3 失败"| F
    E -->|"1 执行中"| G["ReceivableServiceContext.execute"]
    G --> H["RedisLock.lock<br/>ds:governance:run:consume 或 service"]
    H --> I["调用 IReceivableService.execute"]
    I --> J["更新日志 exec_state=2/3"]
    J --> K["finally unlock"]
    K --> L["后到消息获得锁后执行"]
)");
    const QString audit = qingmo::detail::mermaidLayoutAudit(fig2, MermaidStyle());
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QVERIFY(auditInt(audit, QStringLiteral("labels")) >= 3);
    QCOMPARE(auditInt(audit, QStringLiteral("labelNodeOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("labelLabelOverlaps")), 0);
    QVERIFY(auditInt(audit, QStringLiteral("parallelGroups")) >= 1);
    QCOMPARE(auditInt(audit, QStringLiteral("parallelSeparated")),
             auditInt(audit, QStringLiteral("parallelGroups")));
    QCOMPARE(auditInt(audit, QStringLiteral("edgeNodeOverlaps")), 0);
    QVERIFY2(auditInt(audit, QStringLiteral("straightEdges")) >= 9,
             qPrintable(QStringLiteral("单链相邻层单边应保持垂直直连: ") + audit));

    const MermaidResult fig2Res = renderMermaid(fig2);
    verifyNonEmpty(fig2Res, 150, 300);
    QVERIFY(nonBackgroundPixels(fig2Res.image, MermaidStyle().background) > 1200);

    // 《02-流程图》图 4：边标签“否”不应覆盖下一层菱形
    const QString fig4 = QStringLiteral(R"(flowchart TD
    G{"09:00-21:00 且<br/>工作日/月底/1号?"}
    G -->|"否"| H["窗口外，仅日志"]
    G -->|"是"| G2{"1 小时内已告警?"}
    G2 -->|"是"| H
    G2 -->|"否"| I["企微 markdown<br/>@510425 @507227"]
)");
    const QString audit4 = qingmo::detail::mermaidLayoutAudit(fig4, MermaidStyle());
    QCOMPARE(auditField(audit4, QStringLiteral("ok")), QStringLiteral("1"));
    QVERIFY(auditInt(audit4, QStringLiteral("labels")) >= 3);
    QCOMPARE(auditInt(audit4, QStringLiteral("labelNodeOverlaps")), 0);
    QCOMPARE(auditInt(audit4, QStringLiteral("labelLabelOverlaps")), 0);
    QCOMPARE(auditInt(audit4, QStringLiteral("edgeNodeOverlaps")), 0);
    verifyNonEmpty(renderMermaid(fig4), 150, 150);

    // 虚线与实线平行边的样式/标签仍分别保留
    const MermaidResult styled = renderMermaid(QStringLiteral(
        "flowchart TD\n E{判断} -->|\"A\"| F[目标]\n E -.->|\"B\"| F\n"));
    verifyNonEmpty(styled, 100, 80);
}

void TestDiagrams::flowCrossLayerEdgeAndStateAvoidance()
{
    // 《02-流程图》图 1：I/J(层2)->K(层4) 跨层边绕开 H(层3)，不得穿过节点
    const QString fig1 = QStringLiteral(R"(flowchart TD
    A["充值/转款导入<br/>F1 金额校验"] --> B["资金流水/台账"]
    C["消耗月度汇总 type=4"] --> D["消耗治理 type=5"]
    E["服务费月度汇总 type=6"] --> F["服务费治理 type=7"]
    B --> G["充值治理 type=1/2<br/>F6 滚动补数"]
    G --> H["ds_pre_business_ext_monitor"]
    D --> I["ds_operate_consume_monitor"]
    F --> J["ds_operate_service_monitor"]
    H --> K["结算计划<br/>ds_fin_settlement_business"]
    I --> K
    J --> K
    K --> L["结算单<br/>ds_fin_settlement<br/>F3 原应结算"]
    L --> M["回款计划<br/>ds_fin_business_collection_plan<br/>F5 回款状态"]
)");
    const QString audit = qingmo::detail::mermaidLayoutAudit(fig1, MermaidStyle());
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(audit, QStringLiteral("edgeNodeOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("labelNodeOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("labelLabelOverlaps")), 0);
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    const MermaidResult fig1Res = renderMermaid(fig1, natural);
    verifyNonEmpty(fig1Res, 200, 300);
    const qreal fig1Limit = fig1DirectWidthLimit(natural);
    QVERIFY2(fig1Res.image.width() <= fig1Limit,
             qPrintable(QStringLiteral("图宽应接近直接布局（width=%1, limit=%2）")
                            .arg(fig1Res.image.width())
                            .arg(fig1Limit)));

    // 状态图示例：回边与多条边标签不压节点、不互相重叠
    const QString stateSrc = QStringLiteral(R"(stateDiagram-v2
    [*] --> 草稿
    草稿 --> 编辑中: 开始输入
    编辑中 --> 已保存: Ctrl+S
    已保存 --> 编辑中: 继续修改
    编辑中 --> [*]: 关闭
)");
    const QString stateAudit = qingmo::detail::mermaidLayoutAudit(stateSrc, MermaidStyle());
    QCOMPARE(auditField(stateAudit, QStringLiteral("ok")), QStringLiteral("1"));
    QVERIFY(auditInt(stateAudit, QStringLiteral("labels")) >= 4);
    QCOMPARE(auditInt(stateAudit, QStringLiteral("labelNodeOverlaps")), 0);
    QCOMPARE(auditInt(stateAudit, QStringLiteral("labelLabelOverlaps")), 0);
    QCOMPARE(auditInt(stateAudit, QStringLiteral("edgeNodeOverlaps")), 0);
    verifyNonEmpty(renderMermaid(stateSrc), 100, 120);
}

void TestDiagrams::flowDiamondComponentAndOrthogonalRouting()
{
    // 《02-流程图》图 4：两个连通分量并排居中、菱形更紧凑（非巨大正方形）、
    // 跨层/相邻层边走圆角正交折线，所有标签与边无重叠。
    const QString fig3 = QStringLiteral(R"(flowchart TD
    A["Job 218 每 5 分钟"] --> B["dorisSyncMonitoring"]
    B --> C["3 张映射表 MySQL/Doris 条数差"]
    B --> D{"每小时一次<br/>治理数据检查"}
    D --> E["未挂计划 / 未生成结算单"]
    C --> F["合并异常"]
    E --> F
    F --> G{"09:00-21:00 且<br/>工作日/月底/1号?"}
    G -->|"否"| H["窗口外，仅日志"]
    G -->|"是"| G2{"1 小时内已告警?"}
    G2 -->|"是"| H
    G2 -->|"否"| I["企微 markdown<br/>@510425 @507227"]

    J["滚动任务 近3个月"] --> K["正常充值补数"]
    J --> L["退款/冲红补数"]
    K --> M{"失败?"}
    L --> M
    M -->|"是"| N["failedItems"]
    N --> O["企微失败告警"]
    M -->|"否"| P["后续计划/结算任务增量消费"]
)");
    const QString audit = qingmo::detail::mermaidLayoutAudit(fig3, MermaidStyle());
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QVERIFY(auditInt(audit, QStringLiteral("labels")) >= 6);
    QCOMPARE(auditInt(audit, QStringLiteral("labelNodeOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("labelLabelOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("edgeNodeOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("components")), 2);
    QCOMPARE(auditInt(audit, QStringLiteral("diagonalEdges")), 0);

    // 菱形尺寸上限与 0.82 高宽比（改前为 206x206 正方形巨块）。
    const qreal maxDiamondW = auditField(audit, QStringLiteral("maxDiamondW")).toDouble();
    const qreal maxDiamondH = auditField(audit, QStringLiteral("maxDiamondH")).toDouble();
    QVERIFY2(maxDiamondW > 100.0 && maxDiamondW <= 205.0,
             qPrintable(QStringLiteral("菱形最大宽度应受控: %1").arg(maxDiamondW)));
    QVERIFY2(maxDiamondH > 80.0 && maxDiamondH <= 175.0,
             qPrintable(QStringLiteral("菱形最大高度应受控: %1").arg(maxDiamondH)));
    QVERIFY2(maxDiamondH / maxDiamondW > 0.78 && maxDiamondH / maxDiamondW < 0.86,
             "菱形应保持略扁的高宽比，而不是正方形");

    MermaidStyle natural;
    natural.maxWidth = 0.0;
    const MermaidResult res = renderMermaid(fig3, natural);
    verifyNonEmpty(res, 400, 600);
    QVERIFY2(res.image.width() <= 1000,
             qPrintable(QStringLiteral("双分量并排后总宽应紧凑: %1").arg(res.image.width())));
    QVERIFY2(res.image.height() <= 1200,
             qPrintable(QStringLiteral("菱形缩小与行高统一后总高应更紧凑: %1")
                            .arg(res.image.height())));
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1500);
}

void TestDiagrams::sequenceBottomBoxesAndNestedBlocks()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    const QString seqSrc = QStringLiteral(R"(sequenceDiagram
    participant Q as Quartz
    participant T as DsOperateConsumeMonitorTask
    participant L as IDsDataGovernanceLogService
    participant MQ as ReceivableRabbitMQProducer
    Q->>T: autoInitDsOperateConsumeMonitor(2,'')
    T->>T: getDateList()
    loop 每个日期
        T->>L: insertDsDataGovernanceLog(exec_state=1)
        L-->>T: rows
        Note over T,L: 纯 Qt 离线绘制
        alt exec_state=1
            T->>L: update(exec_state=2/3)
        else exec_state=2/3
            T->>T: 跳过
        end
        T->>MQ: sendMessage(log)
    end
)");
    const MermaidResult res = renderMermaid(seqSrc, natural);
    // 长参与者名改为 2 行折行后画布更紧凑（不再被单行标题撑到 900+），保留足够像素覆盖校验。
    verifyNonEmpty(res, 700, 400);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1500);
    const QString baseAudit = qingmo::detail::mermaidLayoutAudit(seqSrc, natural);
    QCOMPARE(auditField(baseAudit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqParticipants")), 4);
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqBlocks")), 2);
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqNotes")), 1);
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqLabelLabelOverlaps")), 0);
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqLabelCardOverlaps")), 0);
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqCardCardOverlaps")), 0);
    QCOMPARE(auditInt(baseAudit, QStringLiteral("seqLabelOutOfBounds")), 0);
    const qreal baseLogicalW = auditField(baseAudit, QStringLiteral("seqLogicalW")).toDouble();
    QVERIFY2(baseLogicalW >= 700.0 && baseLogicalW <= 950.0,
             qPrintable(QStringLiteral("4 参与者图折行后宽度应紧凑: %1").arg(baseLogicalW)));
    QVERIFY2(auditInt(baseAudit, QStringLiteral("seqMaxCardLines")) >= 2,
             "长参与者名应折为 2 行");

    // 参与者框按方案 1：白色 #FFFFFF 填充、#6B7280 边框、圆角 rx=8、高 65（单行）/72（双行）。
    // 背景 #F9FAFC 与白色仅差 6，容差收紧到 2 避免把画布误计为参与者填充。
    const MermaidPalette pal = mermaidPaletteFor(natural);
    const QColor boxFill = pal.actorFill;
    const QRect topBand(0, 0, res.image.width(), qMin(80, res.image.height()));
    const QRect bottomBand(0, qMax(0, res.image.height() - 80), res.image.width(),
                           qMin(80, res.image.height()));
    const int topFill = countPixelsNear(res.image, boxFill, topBand, 2);
    const int bottomFill = countPixelsNear(res.image, boxFill, bottomBand, 2);
    QVERIFY2(topFill > 600, "顶部应绘制浅色参与者框");
    QVERIFY2(bottomFill > 600, "底部应镜像绘制参与者框");
    QVERIFY2(countPixelsNear(res.image, pal.actorBorder, topBand, 12) > 150,
             "参与者框应使用新中性灰边框");
    // 扫描首个参与者框内一列的最长连续填充像素，确认框高符合布局约定（避免把邻近白色图元计入）。
    // 高度按审计得到的最大折行数换算，兼容不同平台字体度量导致的多行折行差异；
    // 过扁回归（如 40px）仍会因连续填充不足 55px 被捕获。
    int scanFill = 0;
    int runFill = 0;
    const int scanX = qMin(res.image.width() - 1, 24);
    const int scanYMax = qMin(140, res.image.height());
    for (int y = 0; y < scanYMax; ++y) {
        const QColor c = res.image.pixelColor(scanX, y);
        const bool fill = qAbs(c.red() - boxFill.red()) <= 2
            && qAbs(c.green() - boxFill.green()) <= 2
            && qAbs(c.blue() - boxFill.blue()) <= 2;
        if (fill) {
            ++runFill;
            scanFill = qMax(scanFill, runFill);
        } else {
            runFill = 0;
        }
    }
    const int maxCardLines = qMax(1, auditInt(baseAudit, QStringLiteral("seqMaxCardLines")));
    const int expectedCardH = qRound(qMax<qreal>(
        65.0, maxCardLines * 1.5 * natural.fontSizePx + 24.0));
    QVERIFY2(scanFill >= 55 && scanFill <= expectedCardH + 2,
             qPrintable(QStringLiteral("参与者框高度应约为 %1px（连续填充 %2px，不能过扁）")
                            .arg(expectedCardH)
                            .arg(scanFill)));
    QVERIFY2(countPixelsNear(res.image, pal.noteFill, res.image.rect(), 6) > 80,
             "便签应使用新靛蓝浅底");
    QVERIFY2(countPixelsNear(res.image, pal.noteBorder, res.image.rect(), 26) > 10,
             "便签应使用新靛蓝描边");
}

void TestDiagrams::sequenceModernCardsAndWrapping()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    const QString src = QStringLiteral(R"SEQ(sequenceDiagram
    participant T as DsOperateConsumeMonitorTask
    participant L as IDsDataGovernanceLogService
    participant S as DsFinSettlementBusinessServiceImpl
    participant X as SuperLongIdentifierWithoutAnySpacesOrDelimitersAtAll
    T->>L: hello
    L->>S: world
    S->>X: ok
)SEQ");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 500, 200);
    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(audit, QStringLiteral("seqParticipants")), 4);
    QVERIFY2(auditInt(audit, QStringLiteral("seqMaxCardLines")) >= 2,
             "长参与者名应自动折行");
    const qreal maxCardW = auditField(audit, QStringLiteral("seqMaxCardWidth")).toDouble();
    QVERIFY2(maxCardW <= 185.0 && maxCardW >= 100.0,
             qPrintable(QStringLiteral("参与者卡片宽度应受控: %1").arg(maxCardW)));
    QCOMPARE(auditInt(audit, QStringLiteral("seqCardCardOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelCardOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelOutOfBounds")), 0);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 600);

    // 角色强调色条：前三个参与者分别使用由 nodeBorder 派生的 accent（裁剪于卡片顶部）。
    const MermaidPalette pal = mermaidPaletteFor(natural);
    const QRect topBand(0, 0, res.image.width(), qMin(96, res.image.height()));
    for (int i = 0; i < 3; ++i) {
        QVERIFY2(countPixelsNear(res.image, roleAccentForTest(pal, i), topBand, 16) > 60,
                 qPrintable(QStringLiteral("参与者 %1 顶部角色色条未绘制").arg(i)));
    }

    // 单行短名称卡片高度保持 65 契约（扫描首个卡片内部填充像素）。
    const MermaidResult shortRes = renderMermaid(QStringLiteral(
        "sequenceDiagram\n  participant A as A\n  participant B as B\n  A->>B: hi\n"), natural);
    verifyNonEmpty(shortRes, 200, 150);
    int scanFill = 0;
    const int scanX = 24;
    for (int y = 0; y < qMin(120, shortRes.image.height()); ++y) {
        const QColor c = shortRes.image.pixelColor(scanX, y);
        if (qAbs(c.red() - pal.actorFill.red()) <= 2
            && qAbs(c.green() - pal.actorFill.green()) <= 2
            && qAbs(c.blue() - pal.actorFill.blue()) <= 2)
            ++scanFill;
    }
    QVERIFY2(scanFill >= 55 && scanFill <= 68,
             qPrintable(QStringLiteral("单行参与者卡片高度应保持约 65px: fill=%1").arg(scanFill)));
}

void TestDiagrams::sequenceActivationsAndBalancedLabels()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    const QString src = QStringLiteral(R"SEQ(sequenceDiagram
    participant A as Alice
    participant B as Bob
    A->>+B: first
    A->>+B: second
    B->>B: self work
    B-->>-A: reply one
    B-->>-A: reply two
    A->>B: selectDsDataGovernanceLogById
    A->>B: initDsPreBusinessExtMonitorVoDataByTransactionReport
    A->>B: query
    activate B
    B-->>A: done
    deactivate B
)SEQ");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 250, 300);
    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(audit, QStringLiteral("seqActivations")), 3);
    QCOMPARE(auditInt(audit, QStringLiteral("seqAutoClosedActivations")), 0);
    QVERIFY2(auditInt(audit, QStringLiteral("seqMaxLabelLines")) >= 2,
             "长消息标签应自动折行");
    QVERIFY2(auditField(audit, QStringLiteral("seqMaxLabelWidth")).toDouble() <= 260.0,
             "消息标签宽度应受最大宽度约束");
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelLabelOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelCardOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelOutOfBounds")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("labelLabelOverlaps")), 0);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1000);

    // 堆叠激活条：层级 0 / 层级 1 使用不同深度的靛蓝填充且水平错位。
    const MermaidPalette pal = mermaidPaletteFor(natural);
    const QColor lvl0 = mixColorsForTest(pal.nodeFill, pal.nodeBorder, 0.34);
    const QColor lvl1 = mixColorsForTest(pal.nodeFill, pal.nodeBorder, 0.48);
    const int c0 = countPixelsNear(res.image, lvl0, res.image.rect(), 4);
    const int c1 = countPixelsNear(res.image, lvl1, res.image.rect(), 4);
    QVERIFY2(c0 > 120, qPrintable(QStringLiteral("外层激活条填充像素不足: %1").arg(c0)));
    QVERIFY2(c1 > 120, qPrintable(QStringLiteral("嵌套激活条填充像素不足: %1").arg(c1)));

    // 短消息保持单行；长消息折行后画布仍紧凑。
    const QString shortSrc = QStringLiteral("sequenceDiagram\n  A->>B: short\n");
    const QString shortAudit = qingmo::detail::mermaidLayoutAudit(shortSrc, natural);
    QCOMPARE(auditInt(shortAudit, QStringLiteral("seqMaxLabelLines")), 1);
    QVERIFY2(auditField(shortAudit, QStringLiteral("seqMaxLabelWidth")).toDouble() <= 80.0,
             "短消息不应被错误折行或撑宽");

    // +/- 语义：`+` 激活目标，`-` 解除发送方；语义错误会导致自动闭合 > 0。
    const QString explicitSrc = QStringLiteral(R"SEQ(sequenceDiagram
    participant A
    participant B
    A->>+B: req
    B->>A: plain
    B-->>-A: done
)SEQ");
    const QString explicitAudit = qingmo::detail::mermaidLayoutAudit(explicitSrc, natural);
    QCOMPARE(auditInt(explicitAudit, QStringLiteral("seqActivations")), 1);
    QCOMPARE(auditInt(explicitAudit, QStringLiteral("seqAutoClosedActivations")), 0);
}

void TestDiagrams::sequenceNotesTitleAutonumberAndNested()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    const QString src = QStringLiteral(R"SEQ(sequenceDiagram
    title 订单流程总览
    autonumber
    actor U as 用户
    participant S as 订单服务 OrderService
    participant P as 支付网关 PaymentGateway
    U->>+S: 创建订单并校验库存（长文本自动折行示例）
    S->>S: validateStockAndBuildOrderContext()
    loop 每个待支付渠道
        S->>+P: charge(orderId, amount, channel)
        alt 支付成功
            P-->>-S: success
        else 支付失败
            Note over S,P: 记录失败原因并等待重试<br/>超过三次触发人工复核
            P-->>-S: failure
        end
    end
    S-->>-U: 返回订单结果
    Note right of S: 服务端日志
    Note left of U: 客户端提示
)SEQ");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 350, 400);
    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(audit, QStringLiteral("seqParticipants")), 3);
    QCOMPARE(auditInt(audit, QStringLiteral("seqBlocks")), 2);
    QCOMPARE(auditInt(audit, QStringLiteral("seqNotes")), 3);
    QCOMPARE(auditInt(audit, QStringLiteral("seqActivations")), 2);
    QCOMPARE(auditInt(audit, QStringLiteral("seqAutoClosedActivations")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqNumberedMessages")), 6);
    QVERIFY2(auditInt(audit, QStringLiteral("seqMaxLabelLines")) >= 2,
             "长消息标签应折行");
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelLabelOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelCardOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqCardCardOverlaps")), 0);
    QCOMPARE(auditInt(audit, QStringLiteral("seqLabelOutOfBounds")), 0);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1500);

    const MermaidPalette pal = mermaidPaletteFor(natural);
    // 标题：顶部区域出现正文色文字且水平居中。
    const int yLimit = qMin(52, res.image.height());
    int minX = res.image.width();
    int maxX = -1;
    int titlePixels = 0;
    for (int y = 0; y < yLimit; ++y) {
        for (int x = 0; x < res.image.width(); ++x) {
            const QColor c = res.image.pixelColor(x, y);
            if (qAbs(c.red() - pal.text.red()) <= 20
                && qAbs(c.green() - pal.text.green()) <= 20
                && qAbs(c.blue() - pal.text.blue()) <= 20) {
                minX = qMin(minX, x);
                maxX = qMax(maxX, x);
                ++titlePixels;
            }
        }
    }
    QVERIFY2(titlePixels > 80, qPrintable(QStringLiteral("标题像素不足: %1").arg(titlePixels)));
    QVERIFY2(qAbs((minX + maxX) / 2.0 - res.image.width() / 2.0) <= 14.0,
             "标题应水平居中");

    // 嵌套块：外层（depth 0）与内层（depth 1）底色深浅不同。
    const QColor outerFill = mixColorsForTest(pal.background, pal.frameTagFill, 0.50);
    const QColor innerFill = mixColorsForTest(pal.background, pal.frameTagFill, 0.62);
    QVERIFY2(countPixelsNear(res.image, outerFill, res.image.rect(), 4) > 300,
             "外层组合片段应绘制极浅底色");
    QVERIFY2(countPixelsNear(res.image, innerFill, res.image.rect(), 4) > 120,
             "嵌套组合片段应有更深一层底色");
    QVERIFY2(countPixelsNear(res.image, pal.noteFill, res.image.rect(), 6) > 150,
             "便签应使用 noteFill");
    QVERIFY2(countPixelsNear(res.image, pal.noteBorder, res.image.rect(), 26) > 20,
             "便签应使用 noteBorder 描边");
    QVERIFY2(countPixelsNear(res.image, pal.frameTagFill, res.image.rect(), 6) > 200,
             "组合片段胶囊标签应使用 frameTagFill");
    QVERIFY2(countPixelsNear(res.image, pal.actorFill, res.image.rect(), 2) > 500,
             "参与者卡片应使用 actorFill");

    // 深色主题复验。
    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidPalette darkPal = mermaidPaletteFor(dark);
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 350, 400);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 1500);
    QVERIFY2(countPixelsNear(darkRes.image, darkPal.noteFill, darkRes.image.rect(), 6) > 150,
             "深色便签底色应使用 noteFill");
    QVERIFY2(countPixelsNear(darkRes.image, darkPal.actorFill, darkRes.image.rect(), 5) > 500,
             "深色参与者卡片应使用 actorFill");
    const QString darkAudit = qingmo::detail::mermaidLayoutAudit(src, dark);
    QCOMPARE(auditInt(darkAudit, QStringLiteral("seqLabelLabelOverlaps")), 0);
    QCOMPARE(auditInt(darkAudit, QStringLiteral("seqLabelOutOfBounds")), 0);

    // autonumber off 不绘制编号。
    const QString offAudit = qingmo::detail::mermaidLayoutAudit(
        QStringLiteral("sequenceDiagram\n  autonumber off\n  A->>B: hi\n"), natural);
    QCOMPARE(auditInt(offAudit, QStringLiteral("seqNumberedMessages")), 0);
}

void TestDiagrams::sequenceRealDocumentFourFigures()
{
    // 真实文档《03-时序图》图 1：数据治理任务 -> MQ -> 串行锁 -> 治理
    const QString fig1 = QStringLiteral(R"SEQ(sequenceDiagram
    participant Q as Quartz
    participant T as DsOperateConsumeMonitorTask
    participant L as IDsDataGovernanceLogService
    participant MQ as ReceivableRabbitMQProducer
    participant C as DsReceivableCustomer
    participant CTX as ReceivableServiceContext
    participant R as RedisLock
    participant S as IReceivableService
    Q->>T: autoInitDsOperateConsumeMonitor(2,'')
    T->>T: getDateList() -> 上月1号 + 当天
    loop 每个日期
        T->>L: insertDsDataGovernanceLog(exec_state=1)
        L-->>T: rows
        T->>MQ: sendMessage(log)
    end
    MQ-->>C: 消息
    C->>L: selectDsDataGovernanceLogById
    alt exec_state=1
        C->>CTX: execute(businessType, log)
        CTX->>R: lock(ds:governance:run:consume)
        R-->>CTX: 获得锁/等待
        CTX->>S: execute(log)
        S-->>CTX: 结果
        CTX->>R: unlock
        C->>L: update(exec_state=2/3)
    else exec_state=2/3
        C->>C: 跳过
    end
)SEQ");
    // 图 2：结算政策调整，按原始行加载（含单参与者便签）
    const QString fig2 = QStringLiteral(R"SEQ(sequenceDiagram
    participant UI as 前端
    participant C as DsFinSettlementController
    participant S as DsFinSettlementServiceImpl
    participant D as IDsOmsOrderChangeDetailService
    participant X as DsOmsOrderChangeDetailMapper.xml
    UI->>C: PUT /finance/settlement/updateSettlementPolicy/{id}
    C->>S: updateSettlementPolicy(id, detailList)
    S->>S: updateSettlementPolicyInTx(id, list)
    S->>D: selectDsOmsOrderChangeDetailList(query)
    Note over S: query.setNoGroupBy("1")
    D->>X: selectDsOmsOrderChangeDetailList
    alt noGroupBy != null
        X-->>D: 原始行（不 sum、不 group by）
    else noGroupBy == null
        X-->>D: 按 business_id + rebate_rate 聚合
    end
    D-->>S: 明细列表
    S->>S: 逐行计算差额/写回
    S-->>C: 结果
    C-->>UI: AjaxResult
)SEQ");
    // 图 3：回款计划，三分支 alt（含空 else 分支）
    const QString fig3 = QStringLiteral(R"SEQ(sequenceDiagram
    participant UI as 前端
    participant S as DsOmsOrderApplyServiceImpl
    participant P as DsFinBusinessCollectionPlan
    UI->>S: 销售订单申请/回款登记
    S->>S: receivedMoney = 0.50
    alt receivedMoney == null || compareTo(0) <= 0
        S->>P: receive_state = 0（未回款）
    else receivedMoney >= returnMoney
        S->>P: receive_state = 1（已回款）
    else
        S->>P: receive_state = 2（部分回款）
    end
    S-->>UI: 保存结果
)SEQ");
    // 图 4：滚动补数与告警，嵌套 alt + loop
    const QString fig4 = QStringLiteral(R"SEQ(sequenceDiagram
    participant Q as Quartz
    participant T as DsPreBusinessExtMonitorTask
    participant S as IDsPreBusinessExtMonitorService
    participant M as Mapper/Doris
    participant F as DsFinSettlementBusinessServiceImpl
    participant X as IWxMessageService
    participant J as Job 218
    Q->>T: autoCreateDsPreBusinessExtMonitorRolling(3)
    loop 当前月..前2个月
        T->>S: initDsPreBusinessExtMonitorVoDataByTransactionReport
        S->>M: 读 Doris 台账、写 monitor
        T->>S: autoCreateDsPreBusinessExtMonitorHisByTransactionReport
        S->>M: 读退款明细、写 monitor
        alt 任一类失败
            T->>T: failedItems.add
        end
    end
    T->>F: sendReceivableAlert(markdown)
    F->>X: sendMarkdownMessageToQwRobot
    X-->>F: 发送结果
    Q->>J: 每 5 分钟
    J->>F: dorisSyncMonitoring()
    F->>M: 3 张映射表 MySQL/Doris 计数
    F->>M: 未挂计划/未生成结算单计数
    alt 有异常
        F->>F: isDorisSyncAlertSendWindow()
        alt 09:00-21:00 且 工作日/月底/1号
            F->>X: sendMarkdownMessageToQwRobot(合并告警 + @)
        else 窗口外/非工作日
            F->>F: 仅日志
        end
    else 无异常
        F->>F: 仅日志
    end
)SEQ");

    const QStringList figs = {fig1, fig2, fig3, fig4};
    const QStringList names = {QStringLiteral("图1"), QStringLiteral("图2"),
                               QStringLiteral("图3"), QStringLiteral("图4")};
    const int participantCounts[] = {8, 5, 3, 7};
    const int blockCounts[] = {2, 1, 1, 4};
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidPalette lightPal = mermaidPaletteFor(natural);
    const MermaidPalette darkPal = mermaidPaletteFor(dark);

    for (int i = 0; i < figs.size(); ++i) {
        const QString& src = figs.at(i);
        const MermaidResult res = renderMermaid(src, natural);
        verifyNonEmpty(res, 400, 300);
        const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
        QVERIFY2(auditField(audit, QStringLiteral("ok")) == QStringLiteral("1"),
                 qPrintable(names.at(i) + QStringLiteral(" 审计失败: ") + audit));
        QCOMPARE(auditInt(audit, QStringLiteral("seqParticipants")), participantCounts[i]);
        QCOMPARE(auditInt(audit, QStringLiteral("seqBlocks")), blockCounts[i]);
        QCOMPARE(auditInt(audit, QStringLiteral("seqLabelLabelOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("seqLabelCardOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("seqCardCardOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("seqLabelOutOfBounds")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("labelLabelOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("labelNodeOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("edgeNodeOverlaps")), 0);
        const qreal logicalW = auditField(audit, QStringLiteral("seqLogicalW")).toDouble();
        QVERIFY2(logicalW <= 1800.0,
                 qPrintable(QStringLiteral("%1 宽度应受控 <=1800: %2")
                                .arg(names.at(i)).arg(logicalW)));
        QVERIFY2(16.0 * 900.0 / logicalW >= 8.0,
                 qPrintable(QStringLiteral("%1 在 900px 显示宽下等效字号应 >=8px: %2")
                                .arg(names.at(i)).arg(16.0 * 900.0 / logicalW, 0, 'f', 2)));
        QVERIFY2(auditField(audit, QStringLiteral("seqMaxCardWidth")).toDouble() <= 185.0,
                 qPrintable(QStringLiteral("%1 参与者卡片最大宽度应受控").arg(names.at(i))));
        QVERIFY2(auditInt(audit, QStringLiteral("seqMaxCardLines")) >= 1,
                 "参与者卡片应至少 1 行");
        QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1500);
        QCOMPARE(res.image.pixelColor(0, 0).rgb(), natural.background.rgb());
        QVERIFY2(countPixelsNear(res.image, lightPal.actorFill, res.image.rect(), 3) > 500,
                 qPrintable(names.at(i) + QStringLiteral(" 参与者卡片填充不足")));
        QVERIFY2(countPixelsNear(res.image, lightPal.edgeLabelFill, res.image.rect(), 4) > 200,
                 qPrintable(names.at(i) + QStringLiteral(" 消息标签盘不足")));
        QVERIFY2(countPixelsNear(res.image, lightPal.frameBorder, res.image.rect(), 24) > 30,
                 qPrintable(names.at(i) + QStringLiteral(" 组合片段边框不足")));
        if (i == 1) {
            QVERIFY2(countPixelsNear(res.image, lightPal.noteFill, res.image.rect(), 6) > 80,
                     "图2 便签应使用 noteFill");
        }

        // 深色主题：背景纯色、卡片与标签盘均可见、审计零重叠。
        const MermaidResult darkRes = renderMermaid(src, dark);
        verifyNonEmpty(darkRes, 400, 300);
        QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
        QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 1500);
        QVERIFY2(countPixelsNear(darkRes.image, darkPal.actorFill, darkRes.image.rect(), 4) > 500,
                 qPrintable(names.at(i) + QStringLiteral(" 深色参与者卡片填充不足")));
        QVERIFY2(countPixelsNear(darkRes.image, darkPal.edgeLabelFill, darkRes.image.rect(), 4)
                     > 200,
                 qPrintable(names.at(i) + QStringLiteral(" 深色消息标签盘不足")));
        const QString darkAudit = qingmo::detail::mermaidLayoutAudit(src, dark);
        QCOMPARE(auditField(darkAudit, QStringLiteral("ok")), QStringLiteral("1"));
        QCOMPARE(auditInt(darkAudit, QStringLiteral("seqLabelLabelOverlaps")), 0);
        QCOMPARE(auditInt(darkAudit, QStringLiteral("seqCardCardOverlaps")), 0);
        QCOMPARE(auditInt(darkAudit, QStringLiteral("seqLabelOutOfBounds")), 0);

        // 默认 maxWidth=760 时按比例缩小且不超过限制。
        const MermaidResult limited = renderMermaid(src, MermaidStyle());
        verifyNonEmpty(limited, 200, 100);
        QVERIFY(limited.image.width() <= 760);
    }

    // 图 1 专项：旧版单行标题撑宽至 2316px，新版折行后应 <=1800 且长参与者名双行显示。
    const QString audit1 = qingmo::detail::mermaidLayoutAudit(fig1, natural);
    const qreal w1 = auditField(audit1, QStringLiteral("seqLogicalW")).toDouble();
    QVERIFY2(w1 <= 1800.0, qPrintable(QStringLiteral("图1 折行后宽度应 <=1800: %1").arg(w1)));
    QVERIFY2(w1 < 2316.0, "图1 宽度应较旧版单行布局显著下降");
    QVERIFY2(auditInt(audit1, QStringLiteral("seqMaxCardLines")) >= 2,
             "图1 长参与者名应折为 2 行");
    QVERIFY2(auditField(audit1, QStringLiteral("seqMaxCardWidth")).toDouble() <= 178.0,
             "图1 参与者卡片最大宽度应约 <=176px");
    QVERIFY2(auditInt(audit1, QStringLiteral("seqBlocks")) >= 2,
             "图1 应包含 loop 与 alt 组合片段");
}

void TestDiagrams::ganttBasicAndErrors()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(gantt
    title 发布计划
    dateFormat YYYY-MM-DD
    axisFormat %m-%d
    todayMarker off
    section 设计
      需求评审 :done, a1, 2024-01-01, 4d
      设计完成 :milestone, m1, 2024-01-06, 0d
    section 开发
      编码 :active, a2, after a1, 2w
      联调 :crit, a3, 2024-01-10, 2024-01-20
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 300, 150);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 2000);
    QVERIFY(res.image.width() <= 1100);
    QVERIFY(res.image.height() <= 700);

    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 200, 100);
    QVERIFY(limited.image.width() <= 760);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 300, 150);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 1500);

    // YYYYMMDD 日期格式与 8h/after 相对工期
    const MermaidResult compact = renderMermaid(QStringLiteral(
        "gantt\n"
        "  title 紧凑计划\n"
        "  dateFormat YYYYMMDD\n"
        "  section S\n"
        "    T1 :a1, 20240101, 8h\n"
        "    T2 :a2, after a1, 2w\n"), natural);
    verifyNonEmpty(compact, 150, 80);
    QVERIFY(nonBackgroundPixels(compact.image, natural.background) > 300);

    // 今天线：范围内默认显示并预留底部标签区，todayMarker off 后关闭
    const QString today = QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"));
    const QString todayBody = QStringLiteral("gantt\n  dateFormat YYYY-MM-DD\n  T :a1, %1, 2d\n");
    const MermaidResult withToday = renderMermaid(todayBody.arg(today), natural);
    const MermaidResult offToday = renderMermaid(
        QStringLiteral("gantt\n  todayMarker off\n  dateFormat YYYY-MM-DD\n  T :a1, %1, 2d\n")
            .arg(today),
        natural);
    verifyNonEmpty(withToday, 100, 60);
    verifyNonEmpty(offToday, 100, 60);
    QVERIFY2(withToday.image.height() >= offToday.image.height() + 20,
             "显示今天线时应额外预留底部“今天”标签区高度");
    QVERIFY(nonBackgroundPixels(withToday.image, natural.background)
            > nonBackgroundPixels(offToday.image, natural.background));

    // 错误路径：无任务、坏日期、坏工期、未知/循环依赖、重复 id
    const QStringList badSources = {
        QStringLiteral("gantt\ntitle 只有标题\n"),
        QStringLiteral("gantt\n  T :a1, 2024-13-40, 3d\n"),
        QStringLiteral("gantt\n  T :a1, 2024-01-01, xyz\n"),
        QStringLiteral("gantt\n  A :a1, 2024-01-01, 2d\n  B :b1, after missing, 2d\n"),
        QStringLiteral("gantt\n  A :a1, after b1, 2d\n  B :b1, after a1, 2d\n"),
        QStringLiteral("gantt\n  A :a1, 2024-01-01, 2d\n  B :a1, 2024-01-02, 2d\n"),
        QStringLiteral("gantt\n  A :a1, 2024-01-01\n")
    };
    for (const QString& bad : badSources) {
        const MermaidResult r = renderMermaid(bad);
        QVERIFY2(!r.ok, qPrintable(bad));
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.image.isNull());
    }
}

void TestDiagrams::ganttComplex()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(gantt
    title 青墨 0.2.0 跨团队发布计划
    dateFormat YYYY/MM/DD
    axisFormat %Y-%m
    section 需求与设计
      多角色需求评审与优先级讨论 :done, a1, 2024/03/01, 5d
      交互原型与视觉稿 :done, a2, 2024/03/04, 8d
      技术方案评审 :active, crit, a3, after a2, 4d
    section 实现阶段
      核心解析器重构 :done, b1, 2024/03/15, 10d
      Mermaid 扩展渲染引擎 :active, b2, after b1, 14d
      主题系统与暗色适配 :crit, b3, 2024/03/25, 2024/04/12
      超长任务名称用于验证左侧名称列自动换行以及任务条右侧标签不裁切 :b4, after b2, 6d
    section 测试与发布
      自动化测试与回归 :c1, 2024/04/13, 2w
      文档与示例更新 :c2, after c1, 5d
      正式发布 :milestone, m1, 2024/05/06, 0d
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 400, 400);
    QVERIFY(res.image.width() <= 1100);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 4000);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 400, 400);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 3000);

    // 超长日期范围按比例缩放，不产生超宽画布
    const MermaidResult wide = renderMermaid(QStringLiteral(
        "gantt\n"
        "  dateFormat YYYY-MM-DD\n"
        "  axisFormat %m-%d\n"
        "  年度任务 :a1, 2024-01-01, 2025-12-31\n"), natural);
    verifyNonEmpty(wide, 200, 60);
    QVERIFY(wide.image.width() <= 1100);
    QVERIFY(nonBackgroundPixels(wide.image, natural.background) > 300);

    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
}

void TestDiagrams::erDiagramBasicAndErrors()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(erDiagram
    CUSTOMER ||--o{ ORDER : places
    ORDER ||--|{ LINE_ITEM : contains
    ORDER ||--o| ADDRESS : "bill to"
    CUSTOMER }o..o{ LINE_ITEM : "非标识关系"
    CUSTOMER {
        int id PK "客户编号"
        string name "客户名称，较长注释用于验证自动换行"
    }
    ORDER {
        int id PK
        int customer_id FK
        string status "状态：草稿、已支付、已完成"
    }
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 200, 200);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 2000);
    QVERIFY(res.image.width() <= 1100);
    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 150, 150);
    QVERIFY(limited.image.width() <= 760);
    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));

    // 各类 crow's foot 符号与方向均能解析渲染
    const QVector<QPair<QString, QString>> pairs = {
        {QStringLiteral("||"), QStringLiteral("||")},
        {QStringLiteral("||"), QStringLiteral("o{")},
        {QStringLiteral("||"), QStringLiteral("|{")},
        {QStringLiteral("|o"), QStringLiteral("o|")},
        {QStringLiteral("}o"), QStringLiteral("o{")},
        {QStringLiteral("}|"), QStringLiteral("|{")}
    };
    for (const auto& pair : pairs) {
        const QString s = QStringLiteral("erDiagram\n  A %1--%2 B : rel\n")
                              .arg(pair.first, pair.second);
        const MermaidResult r = renderMermaid(s);
        QVERIFY2(r.ok, qPrintable(pair.first + QStringLiteral("--") + pair.second
                                  + QStringLiteral(": ") + r.error));
        QVERIFY(nonBackgroundPixels(r.image, MermaidStyle().background) > 100);
    }

    // 单行实体块 + 多键标记
    const MermaidResult inlineBlock = renderMermaid(QStringLiteral(
        "erDiagram\n"
        "  USER { int id PK,FK \"双键\" }\n"
        "  USER ||--o{ LOG : writes\n"));
    verifyNonEmpty(inlineBlock, 100, 80);

    const QStringList badSources = {
        QStringLiteral("erDiagram\n"),
        QStringLiteral("erDiagram\n  A {\n    int id PK\n"),
        QStringLiteral("erDiagram\n  A ||-- B : x\n"),
        QStringLiteral("erDiagram\n  A {\n    onlyone\n  }\n"),
        QStringLiteral("erDiagram\n  foo bar\n")
    };
    for (const QString& bad : badSources) {
        const MermaidResult r = renderMermaid(bad);
        QVERIFY2(!r.ok, qPrintable(bad));
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.image.isNull());
    }
}

void TestDiagrams::erDiagramComplex()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(erDiagram
    title 青墨协作数据模型
    USER {
        int id PK "用户编号"
        string email "邮箱地址，用于登录与通知"
        string display_name "显示名称"
    }
    TEAM {
        int id PK
        string name "团队名称"
    }
    MEMBER {
        int user_id PK,FK
        int team_id PK,FK
        string role "成员角色：owner / admin / member"
    }
    TASK {
        int id PK
        int team_id FK
        int assignee_id FK "负责人编号"
        string title "任务标题"
        string description "较长描述会按列宽自动换行，不裁切文字"
    }
    COMMENT {
        int id PK
        int task_id FK
        int author_id FK
        string body "评论内容"
    }
    LABEL {
        int id PK
        string name "标签名"
    }
    USER ||--o{ MEMBER : joins
    TEAM ||--|{ MEMBER : has
    TEAM ||--o{ TASK : owns
    USER ||--o{ TASK : assigned
    TASK ||--o{ COMMENT : contains
    USER ||--o{ COMMENT : writes
    TASK }o--o{ LABEL : tagged
    USER ||--o{ USER : "invites"
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 300, 300);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 3500);
    QVERIFY(res.image.width() <= 1200);

    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 200, 200);
    QVERIFY(limited.image.width() <= 760);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 300, 300);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 2500);
    QVERIFY(darkRes.image.width() <= 1200);
}

void TestDiagrams::journeyBasicAndErrors()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(journey
    title 用户旅程
    section 开始
      打开应用: 5: 用户, 系统
      阅读文档: 4: 用户
    section 完成
      导出结果: 3.5: 用户, 导出器
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 250, 150);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 2000);
    QVERIFY(res.image.width() <= 900);
    QVERIFY(distinctColors(res.image) > 6);

    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 200, 100);
    QVERIFY(limited.image.width() <= 760);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 250, 150);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 1500);

    // 分数越界夹取到 [1,5]
    const MermaidResult clampRes = renderMermaid(QStringLiteral(
        "journey\n"
        "  section S\n"
        "    过高分: 9: A\n"
        "    过低分: -3: B\n"
        "    无角色: 3: \n"), natural);
    verifyNonEmpty(clampRes, 150, 100);

    const QStringList badSources = {
        QStringLiteral("journey\n"),
        QStringLiteral("journey\n  title X\n"),
        QStringLiteral("journey\n  没有冒号的任务\n"),
        QStringLiteral("journey\n  Make tea: abc: Me\n"),
        QStringLiteral("journey\n  Make tea: 4\n")
    };
    for (const QString& bad : badSources) {
        const MermaidResult r = renderMermaid(bad);
        QVERIFY2(!r.ok, qPrintable(bad));
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.image.isNull());
    }
}

void TestDiagrams::journeyComplex()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(journey
    title 新用户首次使用青墨
    section 启动与打开
      下载安装: 4: 新用户
      打开示例文档: 5: 新用户, 编辑器
      浏览大纲与预览: 4: 新用户
    section 编辑与图表
      输入 Markdown: 5: 编辑器
      插入 Mermaid 图表: 4: 渲染器, 新用户
      调整主题配色: 3: 新用户
    section 导出与分享
      导出 PDF: 4: 导出器, 新用户
      分享给同事: 5: 协作成员, 新用户
      长时间任务名称用于测试自动换行是否清晰: 2.5: 新用户, 模板系统, 插件市场
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 300, 400);
    QVERIFY(res.image.width() <= 900);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 3500);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 300, 400);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 2500);

    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 200, 200);
    QVERIFY(limited.image.width() <= 760);

    // 无 section 的任务也可渲染
    const MermaidResult noSection = renderMermaid(QStringLiteral(
        "journey\n  title 无分组\n  A: 5: X\n  B: 2: Y\n"));
    verifyNonEmpty(noSection, 120, 80);
}

void TestDiagrams::gitGraphBasicAndErrors()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString body = QStringLiteral(
        "    commit id: \"init\" msg: \"初始化\" tag: \"v0.1\"\n"
        "    commit id: \"feat\" msg: \"实现功能\"\n"
        "    branch develop\n"
        "    commit id: \"d1\" msg: \"开发中\" tag: \"rc1\"\n"
        "    checkout main\n"
        "    commit id: \"fix\" msg: \"修复问题\"\n"
        "    merge develop id: \"m1\" msg: \"合并 develop\" tag: \"v0.2\"\n");
    const QString lrSrc = QStringLiteral("gitGraph\n") + body;
    const MermaidResult res = renderMermaid(lrSrc, natural);
    verifyNonEmpty(res, 300, 150);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1500);
    QVERIFY(distinctColors(res.image) > 5);
    QVERIFY(res.image.width() <= 1300);

    const MermaidResult limited = renderMermaid(lrSrc);
    verifyNonEmpty(limited, 200, 100);
    QVERIFY(limited.image.width() <= 760);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(lrSrc, dark);
    verifyNonEmpty(darkRes, 300, 150);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 1000);

    // TB 方向：同一源码应更窄更高
    const MermaidResult tbRes = renderMermaid(QStringLiteral("gitGraph TB:\n") + body, natural);
    verifyNonEmpty(tbRes, 200, 200);
    QVERIFY2(tbRes.image.width() < res.image.width(),
             "TB 方向应比 LR 更窄");
    QVERIFY2(tbRes.image.height() > res.image.height(),
             "TB 方向应比 LR 更高");

    // switch 别名、自动 id、无提交分支短桩线
    const MermaidResult aliasRes = renderMermaid(QStringLiteral(
        "gitGraph LR:\n"
        "  commit\n"
        "  branch empty\n"
        "  switch main\n"
        "  commit msg: \"自动 id 提交\"\n"
        "  commit\n"), natural);
    verifyNonEmpty(aliasRes, 150, 100);

    const QStringList badSources = {
        QStringLiteral("gitGraph\n"),
        QStringLiteral("gitGraph\n  commit id: \"a\"\n  commit id: \"a\"\n"),
        QStringLiteral("gitGraph\n  commit\n  checkout nope\n"),
        QStringLiteral("gitGraph\n  commit\n  merge main\n"),
        QStringLiteral("gitGraph\n  commit\n  cherry-pick nope\n"),
        QStringLiteral("gitGraph\n  commit\n  unknownDirective\n"),
        QStringLiteral("gitGraph XX:\n  commit\n")
    };
    for (const QString& bad : badSources) {
        const MermaidResult r = renderMermaid(bad);
        QVERIFY2(!r.ok, qPrintable(bad));
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.image.isNull());
    }
}

void TestDiagrams::gitGraphComplex()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString body = QStringLiteral(
        "    title 分支合并示例\n"
        "    commit id: \"init\" msg: \"初始化仓库\"\n"
        "    commit id: \"feat-a\" msg: \"实现 Mermaid 渲染器\" tag: \"v0.1\"\n"
        "    branch develop\n"
        "    commit id: \"dev-1\" msg: \"添加 gantt 布局\"\n"
        "    commit id: \"dev-2\" msg: \"添加 erDiagram 布局\" tag: \"rc1\"\n"
        "    checkout main\n"
        "    commit id: \"fix-1\" msg: \"修复主题配色\"\n"
        "    merge develop id: \"m1\" msg: \"合并新图表类型\" tag: \"v0.2\"\n"
        "    branch feature/export\n"
        "    commit id: \"exp-1\" msg: \"优化 PDF 导出\"\n"
        "    cherry-pick dev-1\n"
        "    checkout main\n"
        "    merge feature/export id: \"m2\" msg: \"发布导出增强\"\n"
        "    commit msg: \"自动生成 id 的提交\"\n");
    // 构造合法（含 cherry-pick 与自动 id）的复杂 LR 源码
    const QString cleanBody = body;
    const QString lrSrc = QStringLiteral("gitGraph LR:\n") + cleanBody;
    const MermaidResult lrRes = renderMermaid(lrSrc, natural);
    verifyNonEmpty(lrRes, 400, 150);
    QVERIFY(nonBackgroundPixels(lrRes.image, natural.background) > 2000);
    QVERIFY(distinctColors(lrRes.image) > 6);
    QVERIFY(lrRes.image.width() <= 1800);

    const MermaidResult tbRes = renderMermaid(QStringLiteral("gitGraph TB:\n") + cleanBody, natural);
    verifyNonEmpty(tbRes, 250, 300);
    QVERIFY(tbRes.image.width() <= 900);
    QVERIFY(tbRes.image.height() <= 1400);
    QVERIFY(nonBackgroundPixels(tbRes.image, natural.background) > 1500);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(lrSrc, dark);
    verifyNonEmpty(darkRes, 400, 150);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 1500);

    const MermaidResult limited = renderMermaid(lrSrc);
    verifyNonEmpty(limited, 300, 100);
    QVERIFY(limited.image.width() <= 760);
}

void TestDiagrams::mindmapBasicAndErrors()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(mindmap
  root((青墨))
    编辑
      实时预览
      id[大纲与目录]
    图表
      ((Mermaid))
      ::icon(fa fa-book)
      数学公式
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 250, 100);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 1000);
    QVERIFY(res.image.width() <= 1000);

    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(audit, QStringLiteral("mindmapNodes")), 7);
    QCOMPARE(auditInt(audit, QStringLiteral("mindmapNodeOverlaps")), 0);

    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 150, 100);
    QVERIFY(limited.image.width() <= 760);

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 250, 100);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 800);

    // 单节点与 icon-only 行
    const MermaidResult single = renderMermaid(QStringLiteral("mindmap\n  root\n"), natural);
    verifyNonEmpty(single, 80, 60);
    const QString iconOnlyAudit = qingmo::detail::mermaidLayoutAudit(
        QStringLiteral("mindmap\n  root\n    ::icon(fa fa-book)\n"), natural);
    QCOMPARE(auditField(iconOnlyAudit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(iconOnlyAudit, QStringLiteral("mindmapNodes")), 1);

    QString deepSrc = QStringLiteral("mindmap\n  root\n");
    for (int i = 1; i <= 14; ++i)
        deepSrc += QString(2 * i, QLatin1Char(' ')) + QStringLiteral("N%1\n").arg(i);

    const QStringList badSources = {
        QStringLiteral("mindmap\n"),
        QStringLiteral("mindmap\n  A\n  B\n"),
        deepSrc
    };
    for (const QString& bad : badSources) {
        const MermaidResult r = renderMermaid(bad);
        QVERIFY2(!r.ok, qPrintable(bad.left(40)));
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.image.isNull());
    }
}

void TestDiagrams::mindmapComplex()
{
    MermaidStyle natural;
    natural.maxWidth = 0.0;
    natural.scale = 1.0;
    const QString src = QStringLiteral(R"(mindmap
  root((青墨 Markdown 编辑器))
    核心编辑
      实时预览
      所见即所得
      大纲与目录
    图表与数学
      Mermaid
        流程图
        时序图
        甘特图
        ER 图
        思维导图
      数学公式
      离线渲染
    知识管理
      工作区索引
      闪卡复习
      模板库
        ::icon(fa fa-book)
      空间与标签
    导出与分享
      PDF
      HTML
      Word / EPUB
      静态站点
    长文本节点示例用于验证中文与英文 Mixed Content 自动换行以及不裁切
)");
    const MermaidResult res = renderMermaid(src, natural);
    verifyNonEmpty(res, 400, 300);
    QVERIFY(res.image.width() <= 1300);
    QVERIFY(res.image.height() <= 900);
    QVERIFY(nonBackgroundPixels(res.image, natural.background) > 3500);

    const QString audit = qingmo::detail::mermaidLayoutAudit(src, natural);
    QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
    QCOMPARE(auditInt(audit, QStringLiteral("mindmapNodes")), 25);
    QCOMPARE(auditInt(audit, QStringLiteral("mindmapNodeOverlaps")), 0);

    // 左右两侧均应有分支内容
    const int halfW = res.image.width() / 2;
    const QImage leftHalf = res.image.copy(0, 0, halfW, res.image.height());
    const QImage rightHalf = res.image.copy(halfW, 0, res.image.width() - halfW,
                                            res.image.height());
    QVERIFY2(nonBackgroundPixels(leftHalf, natural.background) > 300,
             "根节点左侧应有分支内容");
    QVERIFY2(nonBackgroundPixels(rightHalf, natural.background) > 300,
             "根节点右侧应有分支内容");

    MermaidStyle dark = darkStyle();
    dark.maxWidth = 0.0;
    const MermaidResult darkRes = renderMermaid(src, dark);
    verifyNonEmpty(darkRes, 400, 300);
    QCOMPARE(darkRes.image.pixelColor(0, 0).rgb(), dark.background.rgb());
    QVERIFY(nonBackgroundPixels(darkRes.image, dark.background) > 2500);

    const MermaidResult limited = renderMermaid(src);
    verifyNonEmpty(limited, 250, 150);
    QVERIFY(limited.image.width() <= 760);

    // 深层链与方括号节点
    const MermaidResult chain = renderMermaid(QStringLiteral(
        "mindmap\n  root[根]\n    L1[一级]\n      L2[二级]\n        L3[三级]\n"
        "          L4[四级]\n            L5[五级]\n"));
    verifyNonEmpty(chain, 150, 100);
    const QString chainAudit = qingmo::detail::mermaidLayoutAudit(
        QStringLiteral("mindmap\n  root[根]\n    L1[一级]\n      L2[二级]\n"
                       "        L3[三级]\n          L4[四级]\n            L5[五级]\n"),
        natural);
    QCOMPARE(auditInt(chainAudit, QStringLiteral("mindmapNodes")), 6);
    QCOMPARE(auditInt(chainAudit, QStringLiteral("mindmapNodeOverlaps")), 0);
}

void TestDiagrams::examplesDocumentAllDiagrams()
{
    const QStringList sources = {
        QStringLiteral(R"(flowchart TD
    A[开始] --> B{输入是否有效}
    B -->|是| C[处理数据]
    B -->|否| D[提示错误]
    C --> E([完成])
    D --> E
    C -.-> F[记录日志]
)"),
        QStringLiteral(R"(sequenceDiagram
    participant U as 用户
    participant E as 编辑器
    participant R as 渲染器
    U->>E: 输入 Markdown
    E->>R: 解析 mermaid 代码块
    R-->>E: 返回图表图片
    E-->>U: 实时预览
    Note over E,R: 纯 Qt 离线绘制
)"),
        QStringLiteral(R"(stateDiagram-v2
    [*] --> 草稿
    草稿 --> 编辑中: 开始输入
    编辑中 --> 已保存: Ctrl+S
    已保存 --> 编辑中: 继续修改
    编辑中 --> [*]: 关闭
)"),
        QStringLiteral(R"(classDiagram
    class Document {
        +String path
        +save()
        +render()
    }
    class Renderer {
        +renderMarkdown()
    }
    class DiagramRenderer {
        +renderMermaid()
    }
    Document --> Renderer
    Renderer <|-- DiagramRenderer
)"),
        QStringLiteral(R"(pie title 图表类型占比
    "流程图" : 40
    "时序图" : 30
    "状态图" : 15
    "类图" : 10
    "饼图" : 5
)"),
        QStringLiteral(R"(gantt
    title 文档发布计划
    dateFormat YYYY-MM-DD
    axisFormat %m-%d
    section 准备
      提纲整理 :done, a1, 2024-05-01, 3d
      资料收集 :active, a2, after a1, 5d
    section 发布
      撰写与校对 :crit, a3, 2024-05-09, 2024-05-18
      发布 :milestone, m1, 2024-05-20, 0d
)"),
        QStringLiteral(R"(erDiagram
    AUTHOR ||--o{ BOOK : writes
    BOOK ||--|{ CHAPTER : contains
    AUTHOR {
        int id PK
        string name "作者姓名"
    }
    BOOK {
        int id PK
        int author_id FK
        string title "书名"
    }
)"),
        QStringLiteral(R"(journey
    title 阅读一篇文档
    section 打开
      选择文件: 5: 用户
      加载预览: 4: 编辑器, 渲染器
    section 阅读
      浏览目录: 4: 用户
      查看图表: 5: 渲染器
)"),
        QStringLiteral(R"(gitGraph
    commit id: "init" msg: "初始化"
    branch feature
    commit id: "f1" msg: "新功能"
    checkout main
    merge feature id: "m1" tag: "v1.0"
    commit id: "fix" msg: "修复问题"
)"),
        QStringLiteral(R"(mindmap
  root((青墨))
    编辑
      实时预览
      大纲与目录
    图表
      Mermaid
      数学公式
    导出
      PDF
      HTML
)")
    };
    for (int i = 0; i < sources.size(); ++i) {
        const MermaidResult res = renderMermaid(sources.at(i));
        QVERIFY2(res.ok, qPrintable(QStringLiteral("示例图 %1 渲染失败: %2")
                                        .arg(i + 1).arg(res.error)));
        QVERIFY(!res.image.isNull());
        QVERIFY(nonBackgroundPixels(res.image, MermaidStyle().background) > 150);
        const QString audit = qingmo::detail::mermaidLayoutAudit(sources.at(i), MermaidStyle());
        QCOMPARE(auditField(audit, QStringLiteral("ok")), QStringLiteral("1"));
        QCOMPARE(auditInt(audit, QStringLiteral("labelNodeOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("labelLabelOverlaps")), 0);
        QCOMPARE(auditInt(audit, QStringLiteral("edgeNodeOverlaps")), 0);
    }
}

QTEST_MAIN(TestDiagrams)
#include "test_diagrams.moc"
