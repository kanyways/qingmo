// QingMo - 自定义外观高级设置对话框实现
#include "ui/appearancesettingsdialog.h"

#include "core/markdownrenderer.h"
#include "themehtml.h"

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFont>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPaintEvent>
#include <QPlainTextEdit>
#include <QPolygonF>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QStyle>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

namespace qingmo {

namespace {

/** 示例 Markdown 文档（保留原始换行）。 */
const char kSampleMarkdown[] = R"MD(# 青墨外观预览

## 排版与阅读

这是一段用于预览**字体族、行距、页边距与自定义 CSS** 的中文示例文本，包含 English Sample 123。

> 引用块：清晰、克制、专注于书写。

行内代码 `qingmo --version`，以及 [示例链接](https://example.com)。

```cpp
int main() {
    return 0;
}
```

- 无序列表项一
- 无序列表项二

1. 有序列表项一
2. 有序列表项二
)MD";

/** 主题色转十六进制 CSS 文本；无效时使用 fallback。 */
QString hexColor(const QColor& color, const QString& fallback = QStringLiteral("#000000"))
{
    return color.isValid() ? color.name(QColor::HexRgb) : fallback;
}

/** 主题色转 rgba() CSS 文本。 */
QString rgbaColor(const QColor& color, int alpha, const QString& fallback = QStringLiteral("#000000"))
{
    const QColor c = color.isValid() ? color : QColor(fallback);
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(alpha);
}

/** 在白色与深色文字间选择与背景对比度更高者（与 theme.cpp 的取色策略一致）。 */
QColor bestTextOn(const QColor& background)
{
    const QColor light(Qt::white);
    const QColor dark(QStringLiteral("#1F2328"));
    return contrastRatio(light, background) >= contrastRatio(dark, background) ? light : dark;
}

/** 在 SpinBox 右侧预留的箭头条内绘制分隔线与上下箭头（主题色随启用状态变化）。 */
void paintStepperArrows(QAbstractSpinBox* box)
{
    if (!box) {
        return;
    }
    const QRect r = box->rect();
    if (r.width() < 64 || r.height() < 18) {
        return;
    }
    const QPalette pal = box->palette();
    const QPalette::ColorGroup group = box->isEnabled() ? QPalette::Active : QPalette::Disabled;
    QColor color = pal.color(group, QPalette::Text);
    if (!color.isValid()) {
        color = box->isEnabled() ? QColor(QStringLiteral("#1F2328")) : QColor(QStringLiteral("#8B93A1"));
    }
    QColor separator = color;
    separator.setAlpha(70);

    QPainter painter(box);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const qreal sepX = static_cast<qreal>(r.right()) - 24.5;
    painter.setPen(QPen(separator, 1.0));
    painter.drawLine(QPointF(sepX, static_cast<qreal>(r.top()) + 7.5),
                     QPointF(sepX, static_cast<qreal>(r.bottom()) - 6.5));

    const qreal cx = static_cast<qreal>(r.right()) - 12.5;
    const qreal cy = static_cast<qreal>(r.center().y()) + 0.5;
    painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPolygonF upArrow;
    upArrow << QPointF(cx - 4.0, cy - 2.5) << QPointF(cx, cy - 7.0)
            << QPointF(cx + 4.0, cy - 2.5);
    painter.drawPolyline(upArrow);
    QPolygonF downArrow;
    downArrow << QPointF(cx - 4.0, cy + 3.0) << QPointF(cx, cy + 7.5)
              << QPointF(cx + 4.0, cy + 3.0);
    painter.drawPolyline(downArrow);
}

/** 处理 SpinBox 右侧箭头条点击：上半步进增大、下半步进减小。 */
bool handleStepperMousePress(QAbstractSpinBox* box, QMouseEvent* event)
{
    if (!box || !event || event->button() != Qt::LeftButton || !box->isEnabled()) {
        return false;
    }
    const QRect r = box->rect();
    if (r.width() < 64) {
        return false;
    }
    const qreal stripLeft = static_cast<qreal>(r.right()) - 23.5;
    if (static_cast<qreal>(event->pos().x()) < stripLeft) {
        return false;
    }
    box->setFocus(Qt::MouseFocusReason);
    if (event->pos().y() < r.center().y()) {
        box->stepUp();
    } else {
        box->stepDown();
    }
    event->accept();
    return true;
}

/** 带自绘步进箭头的整数 SpinBox（禁用原生子控件避免 QSS 残影）。 */
class AppearanceSpinBox : public QSpinBox
{
public:
    explicit AppearanceSpinBox(QWidget* parent = nullptr)
        : QSpinBox(parent)
    {
        setButtonSymbols(QAbstractSpinBox::NoButtons);
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QSpinBox::paintEvent(event);
        paintStepperArrows(this);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (handleStepperMousePress(this, event)) {
            return;
        }
        QSpinBox::mousePressEvent(event);
    }
};

/** 带自绘步进箭头的浮点 SpinBox（禁用原生子控件避免 QSS 残影）。 */
class AppearanceDoubleSpinBox : public QDoubleSpinBox
{
public:
    explicit AppearanceDoubleSpinBox(QWidget* parent = nullptr)
        : QDoubleSpinBox(parent)
    {
        setButtonSymbols(QAbstractSpinBox::NoButtons);
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QDoubleSpinBox::paintEvent(event);
        paintStepperArrows(this);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (handleStepperMousePress(this, event)) {
            return;
        }
        QDoubleSpinBox::mousePressEvent(event);
    }
};

/** 转义用于 QLabel 富文本内联 font-family 的单引号属性值。 */
QString sampleFamilySafe(const QString& family, const QString& fallback)
{
    const QString trimmed = family.trimmed();
    if (trimmed.isEmpty()) {
        return fallback;
    }
    static const QString forbidden = QStringLiteral("\"';,{}\\/<>");
    for (const QChar& c : trimmed) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7F || forbidden.contains(c)) {
            return fallback;
        }
    }
    return trimmed;
}

/** 生成对话框局部追加样式表（在 Theme::appStyleSheet() 之后应用，ID 选择器优先）。 */
QString dialogExtraStyleSheet(const Theme& theme)
{
    const QColor accent = theme.accent.isValid() ? theme.accent : QColor(QStringLiteral("#085DC2"));
    const QColor text = theme.text.isValid() ? theme.text : QColor(QStringLiteral("#1F2328"));
    const QColor muted = theme.muted.isValid() ? theme.muted : QColor(QStringLiteral("#676F79"));
    const QColor windowBg = theme.windowBg.isValid() ? theme.windowBg : QColor(QStringLiteral("#F4F5F7"));
    const QColor panelBg = theme.panelBg.isValid() ? theme.panelBg : QColor(QStringLiteral("#FFFFFF"));
    const QColor editorBg = theme.editorBg.isValid() ? theme.editorBg : panelBg;
    const QColor editorText = theme.editorText.isValid() ? theme.editorText : text;
    const QColor previewBg = theme.previewBg.isValid() ? theme.previewBg : editorBg;
    const QColor previewText = theme.previewText.isValid() ? theme.previewText : text;
    const QColor previewBorder = theme.previewBorder.isValid()
        ? theme.previewBorder
        : (theme.border.isValid() ? theme.border : QColor(QStringLiteral("#D0D7DE")));
    const QColor previewCodeBg = theme.previewCodeBg.isValid() ? theme.previewCodeBg : panelBg;
    const QColor border = theme.border.isValid() ? theme.border : QColor(QStringLiteral("#E3E5E8"));
    const QColor hover = theme.hover.isValid() ? theme.hover : windowBg;
    const QColor selection = theme.selection.isValid() ? theme.selection : hover;
    const QColor editorSelection = theme.editorSelection.isValid() ? theme.editorSelection : selection;
    const QColor accentText = bestTextOn(accent);
    const QColor accentHover = theme.dark ? accent.lighter(110) : accent.darker(108);
    const QColor accentPressed = theme.dark ? accent.lighter(118) : accent.darker(118);
    const QColor errorBase = theme.dark ? QColor(QStringLiteral("#F29B95"))
                                        : QColor(QStringLiteral("#B42318"));
    QColor errorColor = ensureContrast(errorBase, windowBg, 4.5);
    errorColor = ensureContrast(errorColor, panelBg, 4.5);
    const QColor warnColor = ensureContrast(accent, windowBg, 4.5);

    QString css = QStringLiteral(R"QSS(
QDialog#AppearanceSettingsDialog { background-color: %windowBg%; color: %text%; }
QDialog#AppearanceSettingsDialog QScrollArea#AppearanceScrollArea { background: transparent; border: none; }
QDialog#AppearanceSettingsDialog QScrollArea#AppearanceScrollArea > QWidget > QWidget { background: transparent; }
QLabel#AppearanceTitleLabel { color: %text%; font-size: 15pt; font-weight: 700; }
QLabel#AppearanceSubtitleLabel { color: %muted%; font-size: 9pt; }
QLabel#AppearanceThemeBadgeLabel { color: %accent%; background-color: %accentSoft%; border: 1px solid %accentBorder%; border-radius: 11px; padding: 3px 10px; font-size: 9pt; font-weight: 600; }
QLabel#AppearanceTypographySectionLabel, QLabel#AppearanceCssSectionLabel, QLabel#AppearancePreviewSectionLabel { color: %text%; font-weight: 700; }
QLabel#AppearanceCssHintLabel, QLabel#AppearancePreviewNoteLabel, QLabel#AppearanceCssMetaLabel { color: %muted%; font-size: 9pt; }
QLabel#AppearanceCssMetaLabel[tone="warning"] { color: %warnColor%; }
QLabel#AppearanceCssMetaLabel[tone="error"] { color: %errorColor%; }
QLabel#AppearanceFontSampleLabel { color: %previewText%; background-color: %editorBg%; border: 1px solid %border%; border-radius: 7px; padding: 6px 10px; }
QLabel#AppearanceValidationLabel { color: %errorColor%; font-size: 9pt; }
QFontComboBox { background-color: %editorBg%; color: %editorText%; border: 1px solid %border%; border-radius: 7px; padding: 5px 9px; min-height: 20px; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QFontComboBox QLineEdit { background: transparent; border: none; padding: 0px; margin: 0px; color: %editorText%; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QFontComboBox:hover { border-color: %accentBorder%; }
QFontComboBox:focus { border: 2px solid %accent%; padding: 4px 8px; }
QFontComboBox:disabled { background-color: %windowBg%; color: %muted%; border-color: %border%; }
QFontComboBox QAbstractItemView { background-color: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 6px; padding: 4px; outline: 0; selection-background-color: %selection%; selection-color: %text%; }
QSpinBox, QDoubleSpinBox { background-color: %editorBg%; color: %editorText%; border: 1px solid %border%; border-radius: 7px; padding: 5px 26px 5px 8px; min-height: 20px; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QSpinBox:focus, QDoubleSpinBox:focus { border: 2px solid %accent%; padding: 4px 25px 4px 7px; }
QSpinBox:disabled, QDoubleSpinBox:disabled { background-color: %windowBg%; color: %muted%; border-color: %border%; }
QPlainTextEdit#AppearanceCustomCssEdit { background-color: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 8px; padding: 8px; font-family: "JetBrains Mono", "DejaVu Sans Mono", "Consolas", "Menlo", monospace; font-size: 10pt; selection-background-color: %editorSelection%; selection-color: %editorText%; }
QPlainTextEdit#AppearanceCustomCssEdit:focus { border: 2px solid %accent%; padding: 7px; }
QTextBrowser#AppearancePreviewBrowser { background-color: %previewBg%; color: %previewText%; border: 1px solid %previewBorder%; border-radius: 10px; padding: 6px; selection-background-color: %previewCodeBg%; selection-color: %previewText%; }
QTextBrowser#AppearancePreviewBrowser:focus { border: 2px solid %accent%; padding: 5px; }
QPushButton#AppearanceResetButton, QPushButton#AppearanceCancelButton { border-radius: 8px; padding: 6px 14px; }
QPushButton#AppearanceApplyButton { background-color: %accent%; color: %accentText%; border: 1px solid %accent%; border-radius: 8px; padding: 6px 18px; font-weight: 700; }
QPushButton#AppearanceApplyButton:hover { background-color: %accentHover%; border-color: %accentHover%; }
QPushButton#AppearanceApplyButton:pressed { background-color: %accentPressed%; border-color: %accentPressed%; }
QPushButton#AppearanceApplyButton:focus { border: 2px solid %text%; padding: 5px 17px; }
QPushButton#AppearanceApplyButton:disabled { background-color: %panelBg%; color: %muted%; border: 1px solid %border%; font-weight: 400; }
QCheckBox#AppearanceFontFollowCheck, QCheckBox#AppearanceLineHeightFollowCheck, QCheckBox#AppearancePageMarginFollowCheck { color: %muted%; }
QCheckBox#AppearanceFontFollowCheck:focus, QCheckBox#AppearanceLineHeightFollowCheck:focus, QCheckBox#AppearancePageMarginFollowCheck:focus { color: %text%; }
)QSS");

    css.replace(QStringLiteral("%windowBg%"), hexColor(windowBg));
    css.replace(QStringLiteral("%panelBg%"), hexColor(panelBg));
    css.replace(QStringLiteral("%editorBg%"), hexColor(editorBg));
    css.replace(QStringLiteral("%editorText%"), hexColor(editorText));
    css.replace(QStringLiteral("%previewBg%"), hexColor(previewBg));
    css.replace(QStringLiteral("%previewText%"), hexColor(previewText));
    css.replace(QStringLiteral("%previewBorder%"), hexColor(previewBorder));
    css.replace(QStringLiteral("%previewCodeBg%"), hexColor(previewCodeBg));
    css.replace(QStringLiteral("%border%"), hexColor(border));
    css.replace(QStringLiteral("%hover%"), hexColor(hover));
    css.replace(QStringLiteral("%selection%"), hexColor(selection));
    css.replace(QStringLiteral("%editorSelection%"), hexColor(editorSelection));
    css.replace(QStringLiteral("%text%"), hexColor(text));
    css.replace(QStringLiteral("%muted%"), hexColor(muted));
    css.replace(QStringLiteral("%accentText%"), hexColor(accentText));
    css.replace(QStringLiteral("%accentHover%"), hexColor(accentHover));
    css.replace(QStringLiteral("%accentPressed%"), hexColor(accentPressed));
    css.replace(QStringLiteral("%accentSoft%"), rgbaColor(accent, 38));
    css.replace(QStringLiteral("%accentBorder%"), rgbaColor(accent, 100));
    css.replace(QStringLiteral("%accent%"), hexColor(accent));
    css.replace(QStringLiteral("%errorColor%"), hexColor(errorColor));
    css.replace(QStringLiteral("%warnColor%"), hexColor(warnColor));
    return css;
}

} // namespace

AppearanceSettingsDialog::AppearanceSettingsDialog(const AppearanceSettings& current,
                                                   const Theme& theme,
                                                   QWidget* parent)
    : QDialog(parent)
    , theme_(theme)
{
    setObjectName(QStringLiteral("AppearanceSettingsDialog"));
    setWindowTitle(QStringLiteral("外观高级设置"));
    setMinimumSize(720, 560);
    resize(880, 700);
    setSizeGripEnabled(true);

    previewTimer_ = new QTimer(this);
    previewTimer_->setSingleShot(true);
    previewTimer_->setInterval(kPreviewDebounceMs);
    connect(previewTimer_, &QTimer::timeout, this, &AppearanceSettingsDialog::refreshPreviewNow);

    sampleHtml_ = renderMarkdownToHtml(QString::fromUtf8(kSampleMarkdown));

    buildUi();
    setSettings(current);
    applyThemeStyle();
}

AppearanceSettingsDialog::~AppearanceSettingsDialog() = default;

void AppearanceSettingsDialog::buildUi()
{
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(20, 18, 20, 16);
    rootLayout->setSpacing(12);

    // 顶部标题与主题徽标
    auto* titleLabel = new QLabel(QStringLiteral("外观高级设置"), this);
    titleLabel->setObjectName(QStringLiteral("AppearanceTitleLabel"));
    titleLabel->setTextFormat(Qt::PlainText);
    themeBadgeLabel_ = new QLabel(this);
    themeBadgeLabel_->setObjectName(QStringLiteral("AppearanceThemeBadgeLabel"));
    themeBadgeLabel_->setAlignment(Qt::AlignCenter);
    themeBadgeLabel_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* headerLayout = new QHBoxLayout;
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(10);
    headerLayout->addWidget(titleLabel);
    headerLayout->addStretch(1);
    headerLayout->addWidget(themeBadgeLabel_);
    rootLayout->addLayout(headerLayout);

    auto* subtitleLabel = new QLabel(
        QStringLiteral("自定义预览字体、行距、页边距与 CSS；勾选“跟随主题”的项沿用当前主题样式。"), this);
    subtitleLabel->setObjectName(QStringLiteral("AppearanceSubtitleLabel"));
    subtitleLabel->setWordWrap(true);
    rootLayout->addWidget(subtitleLabel);

    // 可滚动内容区
    scrollArea_ = new QScrollArea(this);
    scrollArea_->setObjectName(QStringLiteral("AppearanceScrollArea"));
    scrollArea_->setFrameShape(QFrame::NoFrame);
    scrollArea_->setWidgetResizable(true);
    scrollArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    contentWidget_ = new QWidget(scrollArea_);
    contentWidget_->setObjectName(QStringLiteral("AppearanceContent"));
    contentWidget_->setAutoFillBackground(false);
    auto* contentLayout = new QHBoxLayout(contentWidget_);
    contentLayout->setContentsMargins(0, 0, 2, 0);
    contentLayout->setSpacing(18);

    // 左列：设置表单
    auto* leftWidget = new QWidget(contentWidget_);
    leftWidget->setObjectName(QStringLiteral("AppearanceFormColumn"));
    leftWidget->setMinimumWidth(320);
    auto* leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(10);

    auto* typographyLabel = new QLabel(QStringLiteral("排版"), leftWidget);
    typographyLabel->setObjectName(QStringLiteral("AppearanceTypographySectionLabel"));
    leftLayout->addWidget(typographyLabel);

    auto* grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);

    // 正文字体
    auto* fontLabel = new QLabel(QStringLiteral("正文字体"), leftWidget);
    fontLabel->setTextFormat(Qt::PlainText);
    fontCombo_ = new QFontComboBox(leftWidget);
    fontCombo_->setObjectName(QStringLiteral("AppearanceFontFamilyCombo"));
    fontCombo_->setEditable(true);
    fontCombo_->setInsertPolicy(QComboBox::NoInsert);
    fontCombo_->setMaxVisibleItems(12);
    fontCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    fontCombo_->setAccessibleName(QStringLiteral("正文字体族"));
    fontCombo_->setToolTip(QStringLiteral("选择或输入预览正文字体族；取消勾选“跟随主题”后生效"));
    fontLabel->setBuddy(fontCombo_);
    fontFollowCheck_ = new QCheckBox(QStringLiteral("跟随主题"), leftWidget);
    fontFollowCheck_->setObjectName(QStringLiteral("AppearanceFontFollowCheck"));
    fontFollowCheck_->setChecked(true);
    fontFollowCheck_->setAccessibleName(QStringLiteral("正文字体跟随主题"));
    fontFollowCheck_->setToolTip(QStringLiteral("沿用当前主题的正文字体族"));
    grid->addWidget(fontLabel, 0, 0);
    grid->addWidget(fontCombo_, 0, 1);
    grid->addWidget(fontFollowCheck_, 0, 2);

    fontSampleLabel_ = new QLabel(leftWidget);
    fontSampleLabel_->setObjectName(QStringLiteral("AppearanceFontSampleLabel"));
    fontSampleLabel_->setTextFormat(Qt::RichText);
    fontSampleLabel_->setWordWrap(true);
    fontSampleLabel_->setMinimumHeight(32);
    fontSampleLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    fontSampleLabel_->setAccessibleName(QStringLiteral("字体示例文本"));
    grid->addWidget(fontSampleLabel_, 1, 1, 1, 2);

    // 行距
    auto* lineHeightLabel = new QLabel(QStringLiteral("行距"), leftWidget);
    lineHeightLabel->setTextFormat(Qt::PlainText);
    lineHeightSpin_ = new AppearanceDoubleSpinBox(leftWidget);
    lineHeightSpin_->setObjectName(QStringLiteral("AppearanceLineHeightSpin"));
    lineHeightSpin_->setRange(AppearanceSettings::kMinLineHeight,
                              AppearanceSettings::kMaxLineHeight);
    lineHeightSpin_->setDecimals(2);
    lineHeightSpin_->setSingleStep(AppearanceSettings::kLineHeightStep);
    lineHeightSpin_->setSuffix(QStringLiteral(" 倍"));
    lineHeightSpin_->setValue(kSuggestedLineHeight);
    lineHeightSpin_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    lineHeightSpin_->setAccessibleName(QStringLiteral("正文行距倍率"));
    lineHeightSpin_->setToolTip(QStringLiteral("正文行距倍率（1.00–2.50，步进 0.05）；勾选“跟随主题”时沿用主题预设行距"));
    lineHeightLabel->setBuddy(lineHeightSpin_);
    lineHeightFollowCheck_ = new QCheckBox(QStringLiteral("跟随主题"), leftWidget);
    lineHeightFollowCheck_->setObjectName(QStringLiteral("AppearanceLineHeightFollowCheck"));
    lineHeightFollowCheck_->setChecked(true);
    lineHeightFollowCheck_->setAccessibleName(QStringLiteral("行距跟随主题"));
    lineHeightFollowCheck_->setToolTip(QStringLiteral("沿用当前主题预设行距（如 150%–181%）"));
    grid->addWidget(lineHeightLabel, 2, 0);
    grid->addWidget(lineHeightSpin_, 2, 1);
    grid->addWidget(lineHeightFollowCheck_, 2, 2);

    // 页边距
    auto* pageMarginLabel = new QLabel(QStringLiteral("页边距"), leftWidget);
    pageMarginLabel->setTextFormat(Qt::PlainText);
    pageMarginSpin_ = new AppearanceSpinBox(leftWidget);
    pageMarginSpin_->setObjectName(QStringLiteral("AppearancePageMarginSpin"));
    pageMarginSpin_->setRange(AppearanceSettings::kMinPageMarginPx,
                              AppearanceSettings::kMaxPageMarginPx);
    pageMarginSpin_->setSuffix(QStringLiteral(" px"));
    pageMarginSpin_->setValue(kThemeDefaultMarginPx);
    pageMarginSpin_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    pageMarginSpin_->setAccessibleName(QStringLiteral("预览页边距像素"));
    pageMarginSpin_->setToolTip(QStringLiteral("预览页面四周留白（0–120 像素）；勾选“跟随主题”时沿用默认 30 px"));
    pageMarginLabel->setBuddy(pageMarginSpin_);
    pageMarginFollowCheck_ = new QCheckBox(QStringLiteral("跟随主题"), leftWidget);
    pageMarginFollowCheck_->setObjectName(QStringLiteral("AppearancePageMarginFollowCheck"));
    pageMarginFollowCheck_->setChecked(true);
    pageMarginFollowCheck_->setAccessibleName(QStringLiteral("页边距跟随主题"));
    pageMarginFollowCheck_->setToolTip(QStringLiteral("沿用当前主题默认页边距（30 px）"));
    grid->addWidget(pageMarginLabel, 3, 0);
    grid->addWidget(pageMarginSpin_, 3, 1);
    grid->addWidget(pageMarginFollowCheck_, 3, 2);

    leftLayout->addLayout(grid);

    // 自定义 CSS
    auto* cssSectionLabel = new QLabel(QStringLiteral("自定义 CSS"), leftWidget);
    cssSectionLabel->setObjectName(QStringLiteral("AppearanceCssSectionLabel"));
    leftLayout->addWidget(cssSectionLabel);

    auto* cssHintLabel = new QLabel(
        QStringLiteral("仅支持基础选择器与属性；应用时会移除 @import、url()、expression() 等不安全内容与注释，并去除 < > 字符。"),
        leftWidget);
    cssHintLabel->setObjectName(QStringLiteral("AppearanceCssHintLabel"));
    cssHintLabel->setWordWrap(true);
    leftLayout->addWidget(cssHintLabel);

    cssEdit_ = new QPlainTextEdit(leftWidget);
    cssEdit_->setObjectName(QStringLiteral("AppearanceCustomCssEdit"));
    cssEdit_->setPlaceholderText(QStringLiteral(
        "例如：\nh1 { letter-spacing: 0.5px; }\np { color: #4a5568; }\n（留空表示不追加自定义样式）"));
    cssEdit_->setTabChangesFocus(true);
    cssEdit_->setMinimumHeight(150);
    cssEdit_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    cssEdit_->setAccessibleName(QStringLiteral("自定义 CSS 编辑器"));
    cssEdit_->setToolTip(QStringLiteral("输入追加到预览与导出的 CSS；@import、url()、expression() 等会被移除"));
    QFont monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    monoFont.setStyleHint(QFont::Monospace);
    cssEdit_->setFont(monoFont);
    cssSectionLabel->setBuddy(cssEdit_);
    leftLayout->addWidget(cssEdit_, 1);

    cssMetaLabel_ = new QLabel(leftWidget);
    cssMetaLabel_->setObjectName(QStringLiteral("AppearanceCssMetaLabel"));
    cssMetaLabel_->setWordWrap(true);
    cssMetaLabel_->setAccessibleName(QStringLiteral("自定义 CSS 字节统计"));
    leftLayout->addWidget(cssMetaLabel_);

    errorLabel_ = new QLabel(leftWidget);
    errorLabel_->setObjectName(QStringLiteral("AppearanceValidationLabel"));
    errorLabel_->setWordWrap(true);
    errorLabel_->setTextFormat(Qt::PlainText);
    errorLabel_->setAccessibleName(QStringLiteral("校验错误提示"));
    errorLabel_->setVisible(false);
    leftLayout->addWidget(errorLabel_);

    // 右列：实时预览
    auto* rightWidget = new QWidget(contentWidget_);
    rightWidget->setObjectName(QStringLiteral("AppearancePreviewColumn"));
    rightWidget->setMinimumWidth(250);
    auto* rightLayout = new QVBoxLayout(rightWidget);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(8);

    auto* previewTitleLabel = new QLabel(QStringLiteral("实时预览"), rightWidget);
    previewTitleLabel->setObjectName(QStringLiteral("AppearancePreviewSectionLabel"));
    rightLayout->addWidget(previewTitleLabel);

    previewBrowser_ = new QTextBrowser(rightWidget);
    previewBrowser_->setObjectName(QStringLiteral("AppearancePreviewBrowser"));
    previewBrowser_->setOpenLinks(false);
    previewBrowser_->setOpenExternalLinks(false);
    previewBrowser_->setAcceptDrops(false);
    previewBrowser_->setUndoRedoEnabled(false);
    previewBrowser_->setMinimumHeight(260);
    previewBrowser_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    previewBrowser_->setAccessibleName(QStringLiteral("外观效果实时预览"));
    previewBrowser_->setToolTip(QStringLiteral("按当前设置与主题渲染的示例文档预览"));
    rightLayout->addWidget(previewBrowser_, 1);

    auto* previewNoteLabel = new QLabel(
        QStringLiteral("示例文档仅用于预览；点击“应用”后作用于实际预览与导出。"), rightWidget);
    previewNoteLabel->setObjectName(QStringLiteral("AppearancePreviewNoteLabel"));
    previewNoteLabel->setWordWrap(true);
    rightLayout->addWidget(previewNoteLabel);

    contentLayout->addWidget(leftWidget, 11);
    contentLayout->addWidget(rightWidget, 9);
    scrollArea_->setWidget(contentWidget_);
    rootLayout->addWidget(scrollArea_, 1);

    // 底部操作按钮
    resetButton_ = new QPushButton(QStringLiteral("恢复默认"), this);
    resetButton_->setObjectName(QStringLiteral("AppearanceResetButton"));
    resetButton_->setAutoDefault(false);
    resetButton_->setAccessibleName(QStringLiteral("恢复默认外观设置"));
    resetButton_->setToolTip(QStringLiteral("将字体、行距、页边距与 CSS 重置为跟随主题"));

    cancelButton_ = new QPushButton(QStringLiteral("取消"), this);
    cancelButton_->setObjectName(QStringLiteral("AppearanceCancelButton"));
    cancelButton_->setAutoDefault(false);
    cancelButton_->setAccessibleName(QStringLiteral("取消外观设置"));
    cancelButton_->setToolTip(QStringLiteral("放弃修改并关闭（Esc）"));

    applyButton_ = new QPushButton(QStringLiteral("应用"), this);
    applyButton_->setObjectName(QStringLiteral("AppearanceApplyButton"));
    applyButton_->setAutoDefault(false);
    applyButton_->setDefault(true);
    applyButton_->setAccessibleName(QStringLiteral("应用外观设置"));
    applyButton_->setToolTip(QStringLiteral("保存并应用外观设置（Enter）"));

    auto* footerLayout = new QHBoxLayout;
    footerLayout->setContentsMargins(0, 0, 0, 0);
    footerLayout->setSpacing(8);
    footerLayout->addWidget(resetButton_);
    footerLayout->addStretch(1);
    footerLayout->addWidget(cancelButton_);
    footerLayout->addWidget(applyButton_);
    rootLayout->addLayout(footerLayout);

    // 键盘 Tab 顺序
    setTabOrder(fontCombo_, fontFollowCheck_);
    setTabOrder(fontFollowCheck_, lineHeightSpin_);
    setTabOrder(lineHeightSpin_, lineHeightFollowCheck_);
    setTabOrder(lineHeightFollowCheck_, pageMarginSpin_);
    setTabOrder(pageMarginSpin_, pageMarginFollowCheck_);
    setTabOrder(pageMarginFollowCheck_, cssEdit_);
    setTabOrder(cssEdit_, resetButton_);
    setTabOrder(resetButton_, cancelButton_);
    setTabOrder(cancelButton_, applyButton_);

    // 信号连接
    connect(fontCombo_, &QFontComboBox::currentTextChanged, this, [this](const QString& text) {
        if (updatingControls_ || (fontFollowCheck_ && fontFollowCheck_->isChecked())) {
            return;
        }
        if (!text.trimmed().isEmpty()) {
            lastCustomFont_ = text.trimmed();
        }
        updateFontSample();
        updateValidationState();
        schedulePreviewRefresh();
    });
    connect(fontFollowCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (updatingControls_) {
            return;
        }
        if (checked) {
            const QString current = fontCombo_->currentText().trimmed();
            if (!current.isEmpty()) {
                lastCustomFont_ = current;
            }
            const QString themeFamily = themeBodyFontFamily(theme_);
            QSignalBlocker blocker(fontCombo_);
            fontCombo_->setEditText(themeFamily);
        } else {
            const QString fallback = themeBodyFontFamily(theme_);
            const QString restore = lastCustomFont_.isEmpty() ? fallback : lastCustomFont_;
            QSignalBlocker blocker(fontCombo_);
            fontCombo_->setEditText(restore);
        }
        updateFollowStates();
        updateFontSample();
        updateValidationState();
        schedulePreviewRefresh();
    });
    connect(lineHeightFollowCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (updatingControls_) {
            return;
        }
        updateFollowStates();
        updateValidationState();
        schedulePreviewRefresh();
    });
    connect(lineHeightSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double) {
                if (updatingControls_) {
                    return;
                }
                updateValidationState();
                schedulePreviewRefresh();
            });
    connect(pageMarginFollowCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (updatingControls_) {
            return;
        }
        updateFollowStates();
        updateValidationState();
        schedulePreviewRefresh();
    });
    connect(pageMarginSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
        if (updatingControls_) {
            return;
        }
        updateValidationState();
        schedulePreviewRefresh();
    });
    connect(cssEdit_, &QPlainTextEdit::textChanged, this, [this]() {
        if (updatingControls_) {
            return;
        }
        updateValidationState();
        schedulePreviewRefresh();
    });
    connect(resetButton_, &QPushButton::clicked, this, &AppearanceSettingsDialog::onResetClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(applyButton_, &QPushButton::clicked, this, &AppearanceSettingsDialog::accept);
}

void AppearanceSettingsDialog::applyThemeStyle()
{
    const QColor windowBg = theme_.windowBg.isValid() ? theme_.windowBg : QColor(QStringLiteral("#F4F5F7"));
    const QColor panelBg = theme_.panelBg.isValid() ? theme_.panelBg : QColor(QStringLiteral("#FFFFFF"));
    const QColor editorBg = theme_.editorBg.isValid() ? theme_.editorBg : panelBg;
    const QColor editorText = theme_.editorText.isValid() ? theme_.editorText : theme_.text;
    const QColor text = theme_.text.isValid() ? theme_.text : QColor(QStringLiteral("#1F2328"));
    const QColor muted = theme_.muted.isValid() ? theme_.muted : QColor(QStringLiteral("#676F79"));
    const QColor previewBg = theme_.previewBg.isValid() ? theme_.previewBg : editorBg;
    const QColor previewText = theme_.previewText.isValid() ? theme_.previewText : text;
    const QColor previewCodeBg = theme_.previewCodeBg.isValid() ? theme_.previewCodeBg : panelBg;
    const QColor selection = theme_.selection.isValid() ? theme_.selection : QColor(QStringLiteral("#DDF4FF"));
    const QColor editorSelection = theme_.editorSelection.isValid() ? theme_.editorSelection : selection;

    setStyleSheet(theme_.appStyleSheet() + dialogExtraStyleSheet(theme_));

    QPalette pal = palette();
    pal.setColor(QPalette::Window, windowBg);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, editorBg);
    pal.setColor(QPalette::AlternateBase, panelBg);
    pal.setColor(QPalette::Text, editorText);
    pal.setColor(QPalette::Button, panelBg);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::Highlight, selection);
    pal.setColor(QPalette::HighlightedText, text);
    pal.setColor(QPalette::PlaceholderText, muted);
    pal.setColor(QPalette::ToolTipBase, panelBg);
    pal.setColor(QPalette::ToolTipText, text);
    pal.setColor(QPalette::Disabled, QPalette::WindowText, muted);
    pal.setColor(QPalette::Disabled, QPalette::Text, muted);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, muted);
    pal.setColor(QPalette::Disabled, QPalette::Base, windowBg);
    setPalette(pal);

    if (previewBrowser_) {
        QPalette previewPal = previewBrowser_->palette();
        previewPal.setColor(QPalette::Base, previewBg);
        previewPal.setColor(QPalette::Text, previewText);
        previewPal.setColor(QPalette::Highlight, previewCodeBg);
        previewPal.setColor(QPalette::HighlightedText, previewText);
        previewBrowser_->setPalette(previewPal);
    }

    if (themeBadgeLabel_) {
        const QString themeName = !theme_.name.isEmpty()
            ? theme_.name
            : (!theme_.id.isEmpty() ? theme_.id : QStringLiteral("默认主题"));
        themeBadgeLabel_->setText(QStringLiteral("当前主题：%1").arg(themeName));
        themeBadgeLabel_->setToolTip(QStringLiteral("外观设置叠加在当前主题样式之上"));
    }

    if (fontFollowCheck_ && fontFollowCheck_->isChecked() && fontCombo_) {
        const QString themeFamily = themeBodyFontFamily(theme_);
        QSignalBlocker blocker(fontCombo_);
        fontCombo_->setEditText(themeFamily);
    }
    updateFollowStates();
    updateFontSample();
    if (previewTimer_) {
        previewTimer_->stop();
    }
    refreshPreviewNow();
}

AppearanceSettings AppearanceSettingsDialog::collectSettings() const
{
    AppearanceSettings settings;
    if (fontCombo_ && fontFollowCheck_ && !fontFollowCheck_->isChecked()) {
        settings.fontFamily = fontCombo_->currentText().trimmed();
    }
    if (lineHeightSpin_ && lineHeightFollowCheck_) {
        settings.lineHeight = lineHeightFollowCheck_->isChecked() ? 0.0 : lineHeightSpin_->value();
    }
    if (pageMarginSpin_ && pageMarginFollowCheck_) {
        settings.pageMarginPx = pageMarginFollowCheck_->isChecked()
            ? AppearanceSettings::kFollowThemePageMarginPx
            : pageMarginSpin_->value();
    }
    if (cssEdit_) {
        settings.customCss = cssEdit_->toPlainText();
    }
    return settings;
}

AppearanceSettings AppearanceSettingsDialog::settings() const
{
    return collectSettings().normalized();
}

void AppearanceSettingsDialog::setSettings(const AppearanceSettings& settings)
{
    const AppearanceSettings s = settings.normalized();
    updatingControls_ = true;

    if (fontFollowCheck_) {
        fontFollowCheck_->setChecked(s.fontFamily.isEmpty());
    }
    if (fontCombo_) {
        if (s.fontFamily.isEmpty()) {
            QSignalBlocker blocker(fontCombo_);
            fontCombo_->setEditText(themeBodyFontFamily(theme_));
        } else {
            lastCustomFont_ = s.fontFamily;
            QSignalBlocker blocker(fontCombo_);
            fontCombo_->setEditText(s.fontFamily);
        }
    }
    if (lineHeightFollowCheck_) {
        lineHeightFollowCheck_->setChecked(s.lineHeight <= 0.0);
    }
    if (lineHeightSpin_) {
        QSignalBlocker blocker(lineHeightSpin_);
        lineHeightSpin_->setValue(s.lineHeight > 0.0 ? s.lineHeight : kSuggestedLineHeight);
    }
    if (pageMarginFollowCheck_) {
        pageMarginFollowCheck_->setChecked(s.pageMarginPx < 0);
    }
    if (pageMarginSpin_) {
        QSignalBlocker blocker(pageMarginSpin_);
        pageMarginSpin_->setValue(s.pageMarginPx >= 0 ? s.pageMarginPx : kThemeDefaultMarginPx);
    }
    if (cssEdit_) {
        QSignalBlocker blocker(cssEdit_);
        cssEdit_->setPlainText(s.customCss);
    }

    updatingControls_ = false;
    updateFollowStates();
    updateFontSample();
    updateValidationState();
    schedulePreviewRefresh();
}

void AppearanceSettingsDialog::setTheme(const Theme& theme)
{
    theme_ = theme;
    applyThemeStyle();
}

void AppearanceSettingsDialog::updateFollowStates()
{
    if (fontCombo_ && fontFollowCheck_) {
        fontCombo_->setEnabled(!fontFollowCheck_->isChecked());
    }
    if (lineHeightSpin_ && lineHeightFollowCheck_) {
        lineHeightSpin_->setEnabled(!lineHeightFollowCheck_->isChecked());
    }
    if (pageMarginSpin_ && pageMarginFollowCheck_) {
        pageMarginSpin_->setEnabled(!pageMarginFollowCheck_->isChecked());
    }
}

void AppearanceSettingsDialog::updateFontSample()
{
    if (!fontSampleLabel_) {
        return;
    }
    const QString themeFamily = themeBodyFontFamily(theme_);
    QString family = themeFamily;
    if (fontFollowCheck_ && fontFollowCheck_->isChecked()) {
        family = themeFamily;
    } else if (fontCombo_) {
        family = sampleFamilySafe(fontCombo_->currentText(), themeFamily);
    }
    const QString escaped = family.toHtmlEscaped();
    fontSampleLabel_->setText(
        QStringLiteral("<span style=\"font-family:'%1';\">青墨 Aa 123 · 字体示例</span>").arg(escaped));
    fontSampleLabel_->setToolTip(QStringLiteral("当前示例字体：%1").arg(family));
}

void AppearanceSettingsDialog::updateValidationState()
{
    if (!applyButton_) {
        return;
    }
    const AppearanceSettings raw = collectSettings();
    const int bytes = raw.customCss.toUtf8().size();
    const bool overLimit = bytes > AppearanceSettings::kCssMaxBytes;
    const bool filtered = !overLimit && !raw.customCss.trimmed().isEmpty()
        && sanitizeCustomCss(raw.customCss) != raw.customCss.trimmed();

    if (cssMetaLabel_) {
        QString meta = QStringLiteral("已用 %1 字节 / %2 字节（64 KiB）")
                           .arg(bytes)
                           .arg(AppearanceSettings::kCssMaxBytes);
        if (filtered) {
            meta += QStringLiteral(" · 应用时将自动移除不安全或注释内容");
        }
        if (overLimit) {
            meta += QStringLiteral(" · 超出上限");
        }
        cssMetaLabel_->setText(meta);
        const QString tone = overLimit ? QStringLiteral("error")
            : (filtered ? QStringLiteral("warning") : QString());
        if (cssMetaLabel_->property("tone").toString() != tone) {
            cssMetaLabel_->setProperty("tone", tone);
            if (cssMetaLabel_->style()) {
                cssMetaLabel_->style()->unpolish(cssMetaLabel_);
                cssMetaLabel_->style()->polish(cssMetaLabel_);
            }
        }
    }

    const QString error = currentValidationError();
    const bool valid = error.isEmpty();
    if (errorLabel_) {
        errorLabel_->setText(error);
        errorLabel_->setVisible(!valid);
    }
    applyButton_->setEnabled(valid);
}

QString AppearanceSettingsDialog::currentValidationError() const
{
    const AppearanceSettings raw = collectSettings();
    QString error;
    if (!raw.validate(&error)) {
        return error;
    }
    if (fontFollowCheck_ && !fontFollowCheck_->isChecked() && fontCombo_
        && fontCombo_->currentText().trimmed().isEmpty()) {
        return QStringLiteral("请选择或输入正文字体，或勾选“跟随主题”");
    }
    return QString();
}

void AppearanceSettingsDialog::schedulePreviewRefresh()
{
    if (previewTimer_) {
        previewTimer_->start();
    }
}

void AppearanceSettingsDialog::refreshPreviewNow()
{
    if (!previewBrowser_) {
        return;
    }
    const AppearanceSettings preview = collectSettings().normalized();
    const QString extraCss = appearanceCss(preview, theme_);
    QString css = theme_.previewCss(kPreviewFontPt);
    if (!extraCss.isEmpty()) {
        css += QLatin1Char('\n') + extraCss;
    }
    previewBrowser_->document()->setDefaultStyleSheet(css);
    previewBrowser_->setHtml(sampleHtml_);
    const int margin = effectivePageMargin(preview, theme_, kThemeDefaultMarginPx);
    previewBrowser_->document()->setDocumentMargin(margin);
}

void AppearanceSettingsDialog::onResetClicked()
{
    setSettings(AppearanceSettings());
}

void AppearanceSettingsDialog::accept()
{
    const QString error = currentValidationError();
    if (!error.isEmpty()) {
        if (errorLabel_) {
            errorLabel_->setText(error);
            errorLabel_->setVisible(true);
        }
        if (applyButton_) {
            applyButton_->setEnabled(false);
        }
        return;
    }
    const AppearanceSettings applied = collectSettings().normalized();
    emit settingsApplied(applied);
    QDialog::accept();
}

} // namespace qingmo
