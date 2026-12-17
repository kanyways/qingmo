// QingMo - 扩展管理对话框共享视觉与交互辅助实现
#include "ui/extensionuistyle.h"

#include <QApplication>
#include <QFontMetrics>
#include <QHash>
#include <QLineEdit>
#include <QModelIndex>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QStyleOptionViewItem>

namespace qingmo {

namespace {

/** 将带 alpha 的前景色合成到不透明背景上。 */
QColor compositeOver(const QColor& foreground, const QColor& background)
{
    QColor fg = foreground.toRgb();
    const QColor bg = background.toRgb();
    if (fg.alpha() >= 255) {
        fg.setAlpha(255);
        return fg;
    }
    const qreal alpha = qBound<qreal>(0.0, fg.alphaF(), 1.0);
    return QColor(qRound(fg.red() * alpha + bg.red() * (1.0 - alpha)),
                  qRound(fg.green() * alpha + bg.green() * (1.0 - alpha)),
                  qRound(fg.blue() * alpha + bg.blue() * (1.0 - alpha)));
}

/** 在纯白与深色文字之间挑选与背景对比度更高的前景色。 */
QColor bestTextOnColor(const QColor& background)
{
    const QColor light(Qt::white);
    const QColor dark(QStringLiteral("#1F2328"));
    return contrastRatio(light, background) >= contrastRatio(dark, background) ? light : dark;
}

/** 带 alpha 的颜色副本。 */
QColor withAlpha(const QColor& color, int alpha)
{
    QColor result = color;
    result.setAlpha(alpha);
    return result;
}

/** 构造语义色集合。 */
struct SemanticSet {
    QColor fg;
    QColor bg;
    QColor bgCss;
    QColor borderCss;
    QColor onWindow;
};

SemanticSet makeSemantic(const QColor& base, const QColor& requestedFg, const QColor& panelBg,
                         const QColor& windowBg, int alpha)
{
    SemanticSet set;
    const QColor bgAlpha = withAlpha(base, alpha);
    set.bg = compositeOver(bgAlpha, panelBg);
    set.fg = ensureContrast(requestedFg, set.bg, 4.5);
    set.bgCss = bgAlpha;
    set.borderCss = withAlpha(base, 105);
    set.onWindow = ensureContrast(requestedFg, windowBg, 4.5);
    return set;
}

/** 用 @token@ 替换样式表占位符。 */
QString replaceTokens(QString qss, const QHash<QString, QString>& tokens)
{
    for (auto it = tokens.constBegin(); it != tokens.constEnd(); ++it) {
        qss.replace(it.key(), it.value());
    }
    return qss;
}

} // namespace

QString extensionColorHex(const QColor& color)
{
    return color.toRgb().name(QColor::HexRgb);
}

QString extensionColorRgba(const QColor& color, int alpha)
{
    const QColor rgb = color.toRgb();
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(rgb.red())
        .arg(rgb.green())
        .arg(rgb.blue())
        .arg(alpha);
}

ExtensionUiColors extensionUiColors(const Theme& theme)
{
    ExtensionUiColors c;
    c.windowBg = theme.windowBg;
    c.panelBg = theme.panelBg;
    c.border = theme.border;

    c.text = ensureContrast(theme.text, theme.panelBg, 4.5);
    c.textOnWindow = ensureContrast(theme.text, theme.windowBg, 4.5);
    c.mutedOnPanel = ensureContrast(theme.muted, theme.panelBg, 4.5);
    c.mutedOnWindow = ensureContrast(theme.muted, theme.windowBg, 4.5);

    c.accent = theme.accent;
    c.accentText = bestTextOnColor(theme.accent);
    c.accentHover = theme.dark ? theme.accent.lighter(110) : theme.accent.darker(108);
    c.accentPressed = theme.dark ? theme.accent.lighter(118) : theme.accent.darker(118);
    c.accentSoft = withAlpha(theme.accent, 38);
    c.accentSoftBg = compositeOver(c.accentSoft, theme.panelBg);
    c.accentSoftHover = withAlpha(theme.accent, 62);
    c.accentSoftPressed = withAlpha(theme.accent, 86);
    c.accentBorder = withAlpha(theme.accent, 100);
    c.accentOnPanel = ensureContrast(theme.accent, theme.panelBg, 4.5);
    c.accentOnSoft = ensureContrast(theme.accent, c.accentSoftBg, 4.5);
    c.accentOnWindow = ensureContrast(theme.accent, theme.windowBg, 4.5);
    c.focusOnAccent = ensureContrast(theme.text, theme.accent, 3.0);

    c.hover = theme.hover;
    c.selection = theme.selection;
    c.editorBg = theme.editorBg;
    c.editorText = ensureContrast(theme.editorText, theme.editorBg, 4.5);
    c.editorSelection = theme.editorSelection;

    const int alpha = theme.dark ? 42 : 24;
    const SemanticSet error = makeSemantic(QColor(QStringLiteral("#D9534F")),
                                            QColor(QStringLiteral("#B42318")), theme.panelBg,
                                            theme.windowBg, alpha);
    const SemanticSet success = makeSemantic(QColor(QStringLiteral("#3FA36B")),
                                              QColor(QStringLiteral("#1E7A4B")), theme.panelBg,
                                              theme.windowBg, alpha);
    const SemanticSet warning = makeSemantic(QColor(QStringLiteral("#D98E2B")),
                                              QColor(QStringLiteral("#9A5B00")), theme.panelBg,
                                              theme.windowBg, alpha);
    if (theme.dark) {
        // 深色主题沿用与 Theme::appStyleSheet 相同的浅色前景基色。
        const SemanticSet errorDark = makeSemantic(QColor(QStringLiteral("#F06A65")),
                                                   QColor(QStringLiteral("#F29B95")), theme.panelBg,
                                                   theme.windowBg, alpha);
        const SemanticSet successDark = makeSemantic(QColor(QStringLiteral("#4CB782")),
                                                     QColor(QStringLiteral("#85D6A9")),
                                                     theme.panelBg, theme.windowBg, alpha);
        const SemanticSet warningDark = makeSemantic(QColor(QStringLiteral("#E3A04A")),
                                                     QColor(QStringLiteral("#F0BE73")),
                                                     theme.panelBg, theme.windowBg, alpha);
        c.errorFg = errorDark.fg;
        c.errorBg = errorDark.bg;
        c.errorBgCss = errorDark.bgCss;
        c.errorBorderCss = errorDark.borderCss;
        c.errorOnWindow = errorDark.onWindow;
        c.successFg = successDark.fg;
        c.successBg = successDark.bg;
        c.successBgCss = successDark.bgCss;
        c.successBorderCss = successDark.borderCss;
        c.successOnWindow = successDark.onWindow;
        c.warningFg = warningDark.fg;
        c.warningBg = warningDark.bg;
        c.warningBgCss = warningDark.bgCss;
        c.warningBorderCss = warningDark.borderCss;
        c.warningOnWindow = warningDark.onWindow;
    } else {
        c.errorFg = error.fg;
        c.errorBg = error.bg;
        c.errorBgCss = error.bgCss;
        c.errorBorderCss = error.borderCss;
        c.errorOnWindow = error.onWindow;
        c.successFg = success.fg;
        c.successBg = success.bg;
        c.successBgCss = success.bgCss;
        c.successBorderCss = success.borderCss;
        c.successOnWindow = success.onWindow;
        c.warningFg = warning.fg;
        c.warningBg = warning.bg;
        c.warningBgCss = warning.bgCss;
        c.warningBorderCss = warning.borderCss;
        c.warningOnWindow = warning.onWindow;
    }
    return c;
}

Theme defaultExtensionUiTheme(const QWidget* widget)
{
    const QPalette pal = widget ? widget->palette() : QApplication::palette();
    const QColor base = pal.color(QPalette::Window);
    if (base.isValid() && base.lightness() < 128) {
        return makeThemeById(defaultDarkThemeId());
    }
    return makeThemeById(defaultLightThemeId());
}

QString extensionUiStyleSheet(const ExtensionUiColors& c)
{
    const QString qss = QStringLiteral(R"QSS(
/* 基础对话框 */
QDialog[extDialog="true"] { background-color: @windowBg@; color: @textOnWindow@; }
QDialog[extDialog="true"] QWidget { color: @textOnWindow@; font-family: "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Microsoft YaHei", "WenQuanYi Micro Hei", sans-serif; font-size: 10pt; }
QDialog[extDialog="true"] QLabel { background: transparent; color: @text@; }
/* 注意：以下属性规则必须带上 QDialog[extDialog="true"] 前缀，
 * 否则会被上方后代选择器 `QDialog[extDialog="true"] QWidget` 的 color/font-size 覆盖。 */
QDialog[extDialog="true"] QLabel[dialogTitle="true"] { color: @textOnWindow@; font-size: 16pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[subtitle="true"] { color: @mutedOnWindow@; font-size: 9pt; }
QDialog[extDialog="true"] QLabel[section="true"] { color: @mutedOnPanel@; font-size: 9pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[emptyTitle="true"] { color: @textOnWindow@; font-size: 13pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[emptyDesc="true"] { color: @mutedOnWindow@; font-size: 10pt; }
QDialog[extDialog="true"] QLabel[mutedPanel="true"] { color: @mutedOnPanel@; font-size: 9pt; }

/* 输入框与下拉框 */
QDialog[extDialog="true"] QLineEdit { background-color: @editorBg@; color: @editorText@; border: 1px solid @border@; border-radius: 7px; padding: 6px 10px; min-height: 20px; selection-background-color: @editorSelection@; selection-color: @editorText@; }
QDialog[extDialog="true"] QLineEdit:focus { border: 2px solid @accent@; padding: 5px 9px; }
QDialog[extDialog="true"] QLineEdit:disabled { background-color: @windowBg@; color: @mutedOnWindow@; }
QLineEdit#PluginDetailPath { background-color: transparent; color: @mutedOnPanel@; border: none; border-radius: 4px; padding: 0px; min-height: 0px; font-size: 9pt; selection-background-color: @editorSelection@; selection-color: @editorText@; }
QLineEdit#PluginDetailPath:focus { border: 1px solid @accent@; padding: 0px 2px; }
QDialog[extDialog="true"] QComboBox { background-color: @editorBg@; color: @editorText@; border: 1px solid @border@; border-radius: 7px; padding: 6px 28px 6px 10px; min-height: 20px; selection-background-color: @editorSelection@; selection-color: @editorText@; }
QDialog[extDialog="true"] QComboBox:hover { border-color: @accent@; }
QDialog[extDialog="true"] QComboBox:focus, QDialog[extDialog="true"] QComboBox:on { border: 2px solid @accent@; padding: 5px 27px 5px 9px; }
QDialog[extDialog="true"] QComboBox:disabled { background-color: @windowBg@; color: @mutedOnWindow@; }
QDialog[extDialog="true"] QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: top right; width: 24px; border: none; background: transparent; }
QDialog[extDialog="true"] QComboBox::down-arrow { image: none; width: 0px; height: 0px; }
QDialog[extDialog="true"] QComboBox QAbstractItemView { background-color: @panelBg@; color: @text@; border: 1px solid @border@; border-radius: 6px; padding: 4px; outline: 0; selection-background-color: @accentSoftBg@; selection-color: @accentOnSoft@; }
QDialog[extDialog="true"] QComboBox QAbstractItemView::item { padding: 6px 10px; border-radius: 4px; min-height: 22px; }
QDialog[extDialog="true"] QComboBox QAbstractItemView::item:hover { background-color: @hover@; }
QDialog[extDialog="true"] QComboBox QAbstractItemView::item:selected { background-color: @accentSoftBg@; color: @accentOnSoft@; }

/* 按钮 */
QDialog[extDialog="true"] QPushButton { background-color: @panelBg@; color: @text@; border: 1px solid @border@; border-radius: 7px; padding: 6px 14px; min-height: 20px; }
QDialog[extDialog="true"] QPushButton:hover { background-color: @hover@; }
QDialog[extDialog="true"] QPushButton:pressed { background-color: @selection@; }
QDialog[extDialog="true"] QPushButton:focus { border: 2px solid @accent@; padding: 5px 13px; }
QDialog[extDialog="true"] QPushButton:disabled { background-color: @panelBg@; color: @mutedOnPanel@; border-color: @border@; }
QPushButton#PluginInstallButton, QPushButton#MarketPrimaryButton, QPushButton#PluginEmptyInstallButton,
QPushButton#PluginInstallEnableButton, QPushButton#PluginEnableConfirmButton,
QPushButton#MarketEmptyChooseFolderButton, QPushButton#TemplateImportConfirmButton {
    background-color: @accent@; color: @accentText@; border: 1px solid @accent@; font-weight: bold;
}
QPushButton#PluginInstallButton:hover, QPushButton#MarketPrimaryButton:hover, QPushButton#PluginEmptyInstallButton:hover,
QPushButton#PluginInstallEnableButton:hover, QPushButton#PluginEnableConfirmButton:hover,
QPushButton#MarketEmptyChooseFolderButton:hover, QPushButton#TemplateImportConfirmButton:hover {
    background-color: @accentHover@; border-color: @accentHover@;
}
QPushButton#PluginInstallButton:pressed, QPushButton#MarketPrimaryButton:pressed, QPushButton#PluginEmptyInstallButton:pressed,
QPushButton#PluginInstallEnableButton:pressed, QPushButton#PluginEnableConfirmButton:pressed,
QPushButton#MarketEmptyChooseFolderButton:pressed, QPushButton#TemplateImportConfirmButton:pressed {
    background-color: @accentPressed@; border-color: @accentPressed@;
}
QPushButton#PluginInstallButton:focus, QPushButton#MarketPrimaryButton:focus, QPushButton#PluginEmptyInstallButton:focus,
QPushButton#PluginInstallEnableButton:focus, QPushButton#PluginEnableConfirmButton:focus,
QPushButton#MarketEmptyChooseFolderButton:focus, QPushButton#TemplateImportConfirmButton:focus {
    border: 2px solid @focusOnAccent@; padding: 5px 13px;
}
QPushButton#PluginInstallButton:disabled, QPushButton#MarketPrimaryButton:disabled, QPushButton#PluginEmptyInstallButton:disabled,
QPushButton#PluginInstallEnableButton:disabled, QPushButton#PluginEnableConfirmButton:disabled,
QPushButton#MarketEmptyChooseFolderButton:disabled, QPushButton#TemplateImportConfirmButton:disabled {
    background-color: @panelBg@; color: @mutedOnPanel@; border: 1px solid @border@; font-weight: normal;
}
QPushButton#PluginUninstallButton, QPushButton#MarketRemoveButton, QPushButton#PluginUninstallConfirmButton,
QPushButton#MarketOverwriteConfirmButton, QPushButton#MarketRemoveConfirmButton {
    background-color: @panelBg@; color: @errorOnWindow@; border: 1px solid @errorBorderCss@;
}
QPushButton#PluginUninstallButton:hover, QPushButton#MarketRemoveButton:hover, QPushButton#PluginUninstallConfirmButton:hover,
QPushButton#MarketOverwriteConfirmButton:hover, QPushButton#MarketRemoveConfirmButton:hover {
    background-color: @errorBgCss@; border-color: @errorOnWindow@;
}
QPushButton#PluginUninstallButton:pressed, QPushButton#MarketRemoveButton:pressed, QPushButton#PluginUninstallConfirmButton:pressed,
QPushButton#MarketOverwriteConfirmButton:pressed, QPushButton#MarketRemoveConfirmButton:pressed {
    background-color: @errorBgCss@; border-color: @errorOnWindow@;
}
QPushButton#PluginUninstallButton:disabled, QPushButton#MarketRemoveButton:disabled {
    background-color: @panelBg@; color: @mutedOnPanel@; border-color: @border@;
}
QPushButton#MarketRetryButton { background-color: @accentSoftBg@; color: @accentOnSoft@; border: 1px solid @accentBorderCss@; font-weight: bold; padding: 4px 12px; }
QPushButton#MarketRetryButton:hover { background-color: @accentSoftHover@; border-color: @accent@; }
QPushButton#MarketRetryButton:focus { border: 2px solid @accent@; padding: 3px 11px; }
QToolButton#MarketSourceButton { background-color: @panelBg@; color: @text@; border: 1px solid @border@; border-radius: 7px; padding: 6px 12px; min-height: 20px; }
QToolButton#MarketSourceButton:hover { background-color: @hover@; }
QToolButton#MarketSourceButton:pressed { background-color: @selection@; }
QToolButton#MarketSourceButton:focus { border: 2px solid @accent@; padding: 5px 11px; }
QToolButton#MarketSourceButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 6px; }

/* 列表与卡片 */
QListWidget#PluginList, QListWidget#MarketPackageList { background-color: @panelBg@; color: @text@; border: 1px solid @border@; border-radius: 10px; padding: 4px; outline: 0; }
QListWidget#PluginList:focus, QListWidget#MarketPackageList:focus { border: 2px solid @accent@; padding: 3px; }
QListWidget#PluginList::item, QListWidget#MarketPackageList::item { border: none; background: transparent; padding: 0px; }
QFrame#PluginDetail, QFrame#MarketDetail, QFrame[extCard="true"] { background-color: @panelBg@; border: 1px solid @border@; border-radius: 10px; }
QScrollArea#PluginDetailScroll, QScrollArea#MarketDetailScroll, QScrollArea#PluginInstallScroll, QScrollArea#PluginEnableScroll { background: transparent; border: none; }
QScrollArea#PluginDetailScroll > QWidget > QWidget, QScrollArea#MarketDetailScroll > QWidget > QWidget { background: transparent; }
QScrollArea#PluginInstallScroll > QWidget > QFrame > QWidget, QScrollArea#PluginEnableScroll > QWidget > QFrame > QWidget { background: transparent; }
QDialog[extDialog="true"] QLabel[fieldLabel="true"] { color: @mutedOnPanel@; font-size: 9pt; }
QWidget#PluginDetailContent, QWidget#MarketDetailContent, QWidget#PluginListStack, QWidget#MarketListStack,
QWidget#PluginDetailStack, QWidget#MarketDetailStack, QWidget#MarketConflictRow,
QWidget#MarketDetailBadgesRow, QWidget#MarketSourceBar { background: transparent; }
QFrame#PluginDetailFooter, QFrame#MarketDetailFooter { background: transparent; border: none; border-top: 1px solid @border@; }
QListWidget#MarketTemplateList { background-color: @editorBg@; color: @editorText@; border: 1px solid @border@; border-radius: 8px; padding: 3px; outline: 0; }
QListWidget#MarketTemplateList:focus { border: 2px solid @accent@; padding: 2px; }
QListWidget#MarketTemplateList::item { padding: 5px 7px; border-radius: 5px; color: @editorText@; }
QListWidget#MarketTemplateList::item:hover { background-color: @hover@; }
QListWidget#MarketTemplateList::item:selected { background-color: @accentSoftBg@; color: @accentOnSoft@; }
QPlainTextEdit#MarketPreviewText, QPlainTextEdit#TemplateImportPreviewText { background-color: @editorBg@; color: @editorText@; border: 1px solid @border@; border-radius: 8px; padding: 8px; font-family: "JetBrains Mono", "DejaVu Sans Mono", "Cascadia Code", "Consolas", "Menlo", monospace; font-size: 10pt; selection-background-color: @editorSelection@; selection-color: @editorText@; }

/* 标题与详情排版 */
QLabel#PluginDetailName, QLabel#MarketDetailTitle { color: @text@; font-size: 14pt; font-weight: bold; }
QLabel#PluginInstallTitle { color: @textOnWindow@; font-size: 14pt; font-weight: bold; }
QLabel#PluginDetailMeta, QLabel#PluginDetailId, QLabel#MarketDetailMeta, QLabel#MarketInstalledInfo { color: @mutedOnPanel@; font-size: 9pt; }
QLabel#PluginDetailDescription, QLabel#MarketDetailSummary { color: @text@; }
QLabel#PluginDetailError, QLabel#MarketDetailError { font-size: 9pt; }
QLabel#MarketConflictSummary { color: @text@; font-size: 9pt; }
QLabel#MarketSourceLabel { color: @mutedOnWindow@; font-size: 9pt; }
QLabel#MarketSourceWarnings { color: @warningOnWindow@; font-size: 9pt; font-weight: bold; }
QLabel#PluginSummaryLabel, QLabel#MarketSummaryLabel { color: @accentOnSoft@; background-color: @accentSoftBg@; border: 1px solid @accentBorderCss@; border-radius: 11px; padding: 3px 10px; font-size: 9pt; font-weight: bold; }

/* 徽标 / 胶囊 / 横幅 */
QDialog[extDialog="true"] QLabel[badge="success"], QDialog[extDialog="true"] QLabel[badge="enabled"] { color: @successFg@; background-color: @successBgCss@; border: 1px solid @successBorderCss@; border-radius: 11px; padding: 2px 9px; font-size: 9pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[badge="muted"], QDialog[extDialog="true"] QLabel[badge="disabled"] { color: @mutedOnPanel@; background-color: @hover@; border: 1px solid @border@; border-radius: 11px; padding: 2px 9px; font-size: 9pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[badge="error"] { color: @errorFg@; background-color: @errorBgCss@; border: 1px solid @errorBorderCss@; border-radius: 11px; padding: 2px 9px; font-size: 9pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[badge="warning"] { color: @warningFg@; background-color: @warningBgCss@; border: 1px solid @warningBorderCss@; border-radius: 11px; padding: 2px 9px; font-size: 9pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[badge="info"], QDialog[extDialog="true"] QLabel[badge="update"] { color: @accentOnSoft@; background-color: @accentSoftBg@; border: 1px solid @accentBorderCss@; border-radius: 11px; padding: 2px 9px; font-size: 9pt; font-weight: bold; }
QDialog[extDialog="true"] QLabel[chip="true"] { color: @mutedOnPanel@; background-color: @hover@; border: 1px solid @border@; border-radius: 10px; padding: 2px 8px; font-size: 9pt; }
QDialog[extDialog="true"] QLabel[chip="accent"] { color: @accentOnSoft@; background-color: @accentSoftBg@; border: 1px solid @accentBorderCss@; border-radius: 10px; padding: 2px 8px; font-size: 9pt; }
QDialog[extDialog="true"] QLabel[banner="error"] { color: @errorFg@; background-color: @errorBgCss@; border: 1px solid @errorBorderCss@; border-radius: 8px; padding: 8px 10px; font-size: 9pt; }
QDialog[extDialog="true"] QLabel[banner="warning"] { color: @warningFg@; background-color: @warningBgCss@; border: 1px solid @warningBorderCss@; border-radius: 8px; padding: 8px 10px; font-size: 9pt; }
QDialog[extDialog="true"] QLabel[banner="info"] { color: @accentOnSoft@; background-color: @accentSoftBg@; border: 1px solid @accentBorderCss@; border-radius: 8px; padding: 8px 10px; font-size: 9pt; }
QDialog[extDialog="true"] QLabel[banner="plain"] { color: @text@; background-color: transparent; border: none; padding: 0px; }
QWidget#MarketErrorBar { background-color: transparent; }

/* 状态栏 */
QLabel#PluginStatusLabel, QLabel#MarketStatusLabel { color: @mutedOnWindow@; font-size: 9pt; font-weight: bold; }
QLabel#PluginStatusLabel[tone="info"], QLabel#MarketStatusLabel[tone="info"] { color: @accentOnWindow@; }
QLabel#PluginStatusLabel[tone="success"], QLabel#MarketStatusLabel[tone="success"] { color: @successOnWindow@; }
QLabel#PluginStatusLabel[tone="error"], QLabel#MarketStatusLabel[tone="error"] { color: @errorOnWindow@; }

/* 进度条、滚动条与分隔条 */
QProgressBar#MarketProgressBar { background-color: @border@; border: none; border-radius: 1px; min-height: 3px; max-height: 3px; }
QProgressBar#MarketProgressBar::chunk { background-color: @accent@; border-radius: 2px; }
QSplitter#PluginSplitter::handle, QSplitter#MarketSplitter::handle { background-color: transparent; }
QDialog[extDialog="true"] QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 2px 2px 0px; }
QDialog[extDialog="true"] QScrollBar::handle:vertical { background-color: @border@; border-radius: 4px; min-height: 32px; }
QDialog[extDialog="true"] QScrollBar::handle:vertical:hover { background-color: @mutedOnPanel@; }
QDialog[extDialog="true"] QScrollBar::add-line:vertical, QDialog[extDialog="true"] QScrollBar::sub-line:vertical { height: 0px; background: transparent; }
QDialog[extDialog="true"] QScrollBar::add-page:vertical, QDialog[extDialog="true"] QScrollBar::sub-page:vertical { background: transparent; }
QDialog[extDialog="true"] QScrollBar:horizontal { background: transparent; height: 10px; margin: 0px 2px 2px 2px; }
QDialog[extDialog="true"] QScrollBar::handle:horizontal { background-color: @border@; border-radius: 4px; min-width: 32px; }
QDialog[extDialog="true"] QScrollBar::handle:horizontal:hover { background-color: @mutedOnPanel@; }
QDialog[extDialog="true"] QScrollBar::add-line:horizontal, QDialog[extDialog="true"] QScrollBar::sub-line:horizontal { width: 0px; background: transparent; }
QDialog[extDialog="true"] QScrollBar::add-page:horizontal, QDialog[extDialog="true"] QScrollBar::sub-page:horizontal { background: transparent; }

/* 自绘复选框与开关 */
ExtensionCheckBox { background: transparent; }
)QSS");

    QHash<QString, QString> tokens;
    tokens.insert(QStringLiteral("@windowBg@"), extensionColorHex(c.windowBg));
    tokens.insert(QStringLiteral("@panelBg@"), extensionColorHex(c.panelBg));
    tokens.insert(QStringLiteral("@border@"), extensionColorHex(c.border));
    tokens.insert(QStringLiteral("@text@"), extensionColorHex(c.text));
    tokens.insert(QStringLiteral("@textOnWindow@"), extensionColorHex(c.textOnWindow));
    tokens.insert(QStringLiteral("@mutedOnPanel@"), extensionColorHex(c.mutedOnPanel));
    tokens.insert(QStringLiteral("@mutedOnWindow@"), extensionColorHex(c.mutedOnWindow));
    tokens.insert(QStringLiteral("@accent@"), extensionColorHex(c.accent));
    tokens.insert(QStringLiteral("@accentText@"), extensionColorHex(c.accentText));
    tokens.insert(QStringLiteral("@accentHover@"), extensionColorHex(c.accentHover));
    tokens.insert(QStringLiteral("@accentPressed@"), extensionColorHex(c.accentPressed));
    tokens.insert(QStringLiteral("@accentSoftBg@"), extensionColorHex(c.accentSoftBg));
    tokens.insert(QStringLiteral("@accentSoftHover@"), extensionColorRgba(c.accent, 62));
    tokens.insert(QStringLiteral("@accentSoftPressed@"), extensionColorRgba(c.accent, 86));
    tokens.insert(QStringLiteral("@accentBorderCss@"), extensionColorRgba(c.accent, 100));
    tokens.insert(QStringLiteral("@accentOnSoft@"), extensionColorHex(c.accentOnSoft));
    tokens.insert(QStringLiteral("@accentOnWindow@"), extensionColorHex(c.accentOnWindow));
    tokens.insert(QStringLiteral("@hover@"), extensionColorHex(c.hover));
    tokens.insert(QStringLiteral("@selection@"), extensionColorHex(c.selection));
    tokens.insert(QStringLiteral("@editorBg@"), extensionColorHex(c.editorBg));
    tokens.insert(QStringLiteral("@editorText@"), extensionColorHex(c.editorText));
    tokens.insert(QStringLiteral("@editorSelection@"), extensionColorHex(c.editorSelection));
    tokens.insert(QStringLiteral("@focusOnAccent@"), extensionColorHex(c.focusOnAccent));
    tokens.insert(QStringLiteral("@errorFg@"), extensionColorHex(c.errorFg));
    tokens.insert(QStringLiteral("@errorBgCss@"), extensionColorRgba(c.errorBgCss, c.errorBgCss.alpha()));
    tokens.insert(QStringLiteral("@errorBorderCss@"), extensionColorRgba(c.errorBorderCss, c.errorBorderCss.alpha()));
    tokens.insert(QStringLiteral("@errorOnWindow@"), extensionColorHex(c.errorOnWindow));
    tokens.insert(QStringLiteral("@successFg@"), extensionColorHex(c.successFg));
    tokens.insert(QStringLiteral("@successBgCss@"), extensionColorRgba(c.successBgCss, c.successBgCss.alpha()));
    tokens.insert(QStringLiteral("@successBorderCss@"), extensionColorRgba(c.successBorderCss, c.successBorderCss.alpha()));
    tokens.insert(QStringLiteral("@successOnWindow@"), extensionColorHex(c.successOnWindow));
    tokens.insert(QStringLiteral("@warningFg@"), extensionColorHex(c.warningFg));
    tokens.insert(QStringLiteral("@warningBgCss@"), extensionColorRgba(c.warningBgCss, c.warningBgCss.alpha()));
    tokens.insert(QStringLiteral("@warningBorderCss@"), extensionColorRgba(c.warningBorderCss, c.warningBorderCss.alpha()));
    tokens.insert(QStringLiteral("@warningOnWindow@"), extensionColorHex(c.warningOnWindow));
    return replaceTokens(qss, tokens);
}

ExtensionUiColors applyExtensionUiTheme(QWidget* root, const Theme& theme)
{
    const ExtensionUiColors colors = extensionUiColors(theme);
    if (!root) {
        return colors;
    }
    root->setProperty("extDialog", true);
    root->setStyleSheet(extensionUiStyleSheet(colors));
    // 首次 show 之前切换主题时 Qt 会沿用首次 polish 的调色板与子控件缓存，
    // 导致暗色主题下根背景或列表/面板仍为浅色（与已着色的卡片/徽标混搭）；
    // 这里对根及已创建的子控件强制重新 polish，保证主题在首次显示前即可完整生效。
    if (QStyle* rootStyle = root->style()) {
        rootStyle->unpolish(root);
        rootStyle->polish(root);
    }
    const QList<QWidget*> children = root->findChildren<QWidget*>();
    for (QWidget* child : children) {
        if (QStyle* childStyle = child->style()) {
            childStyle->unpolish(child);
            childStyle->polish(child);
        }
    }
    root->update();
    // 深色主题下占位文本颜色需显式设置，避免沿用系统浅色调色板的深灰占位字。
    QPalette palette = root->palette();
    palette.setColor(QPalette::PlaceholderText, colors.mutedOnWindow);
    root->setPalette(palette);
    const QList<QLineEdit*> lineEdits = root->findChildren<QLineEdit*>();
    for (QLineEdit* edit : lineEdits) {
        QPalette editPalette = edit->palette();
        editPalette.setColor(QPalette::PlaceholderText, colors.mutedOnWindow);
        edit->setPalette(editPalette);
    }
    const QList<ExtensionCheckBox*> boxes = root->findChildren<ExtensionCheckBox*>();
    for (ExtensionCheckBox* box : boxes) {
        box->setColors(colors);
    }
    const QList<ExtensionComboBox*> combos = root->findChildren<ExtensionComboBox*>();
    for (ExtensionComboBox* combo : combos) {
        combo->setArrowColors(colors.mutedOnPanel, colors.mutedOnWindow);
    }
    const QList<ElidedLabel*> elided = root->findChildren<ElidedLabel*>();
    for (ElidedLabel* label : elided) {
        label->setTextColor(colors.mutedOnWindow);
    }
    const QList<ExtensionCardDelegate*> delegates = root->findChildren<ExtensionCardDelegate*>();
    for (ExtensionCardDelegate* delegate : delegates) {
        delegate->setColors(colors);
    }
    return colors;
}

void repolishWidget(QWidget* widget)
{
    if (!widget) {
        return;
    }
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

void setBadgeTone(QLabel* label, const QString& tone)
{
    if (!label) {
        return;
    }
    if (label->property("badge").toString() == tone) {
        return;
    }
    label->setProperty("badge", tone);
    repolishWidget(label);
}

void setBannerTone(QLabel* label, const QString& tone)
{
    if (!label) {
        return;
    }
    const QString effective = tone.isEmpty() ? QStringLiteral("plain") : tone;
    if (label->property("banner").toString() != effective) {
        label->setProperty("banner", effective);
        repolishWidget(label);
    }
}

void setStatusTone(QLabel* label, const QString& text, const QString& tone)
{
    if (!label) {
        return;
    }
    label->setText(text);
    const QString effective = tone.isEmpty() ? QStringLiteral("muted") : tone;
    if (label->property("tone").toString() != effective) {
        label->setProperty("tone", effective);
        repolishWidget(label);
    }
}

QString humanReadableBytes(qint64 bytes)
{
    if (bytes < 0) {
        return QStringLiteral("—");
    }
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KiB").arg(QString::number(bytes / 1024.0, 'f', 1));
    }
    return QStringLiteral("%1 MiB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 2));
}

QString shortHashText(const QString& hash, int chars)
{
    const QString trimmed = hash.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("—");
    }
    if (trimmed.size() <= chars) {
        return trimmed;
    }
    return trimmed.left(qMax(4, chars)) + QStringLiteral("…");
}

QString permissionDisplayLabel(const QString& protocolName)
{
    if (protocolName == QStringLiteral("templates")) {
        return QStringLiteral("模板");
    }
    if (protocolName == QStringLiteral("commands")) {
        return QStringLiteral("命令");
    }
    if (protocolName == QStringLiteral("exportStyles")) {
        return QStringLiteral("导出样式");
    }
    if (protocolName == QStringLiteral("themes")) {
        return QStringLiteral("主题");
    }
    return protocolName;
}

QString permissionDescription(const QString& protocolName)
{
    if (protocolName == QStringLiteral("templates")) {
        return QStringLiteral("导入模板分享包");
    }
    if (protocolName == QStringLiteral("commands")) {
        return QStringLiteral("插入文本与包裹选区");
    }
    if (protocolName == QStringLiteral("exportStyles")) {
        return QStringLiteral("为 HTML/EPUB 导出追加净化 CSS");
    }
    if (protocolName == QStringLiteral("themes")) {
        return QStringLiteral("提供自定义配色主题");
    }
    return QStringLiteral("未知权限");
}

// ---------------- ExtensionComboBox ----------------

ExtensionComboBox::ExtensionComboBox(QWidget* parent)
    : QComboBox(parent)
{
    const ExtensionUiColors colors = extensionUiColors(makeThemeById(defaultLightThemeId()));
    m_arrowColor = colors.mutedOnPanel;
    m_disabledArrowColor = colors.mutedOnWindow;
}

void ExtensionComboBox::setArrowColors(const QColor& normal, const QColor& disabled)
{
    m_arrowColor = normal;
    m_disabledArrowColor = disabled;
    update();
}

void ExtensionComboBox::paintEvent(QPaintEvent* event)
{
    QComboBox::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor color = isEnabled() ? m_arrowColor : m_disabledArrowColor;
    if (!color.isValid()) {
        return;
    }
    const qreal cx = width() - 15.0;
    const qreal cy = height() / 2.0 + 0.5;
    QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    QPainterPath path;
    path.moveTo(cx - 3.8, cy - 1.8);
    path.lineTo(cx, cy + 2.0);
    path.lineTo(cx + 3.8, cy - 1.8);
    painter.drawPath(path);
}

// ---------------- ExtensionFlowLayout ----------------

ExtensionFlowLayout::ExtensionFlowLayout(QWidget* parent, int hSpacing, int vSpacing)
    : QLayout(parent)
    , m_hSpacing(qMax(0, hSpacing))
    , m_vSpacing(qMax(0, vSpacing))
{
}

ExtensionFlowLayout::~ExtensionFlowLayout()
{
    while (QLayoutItem* item = takeAt(0)) {
        delete item;
    }
}

void ExtensionFlowLayout::addItem(QLayoutItem* item)
{
    if (item) {
        m_items.append(item);
    }
}

int ExtensionFlowLayout::horizontalSpacing() const
{
    return m_hSpacing;
}

int ExtensionFlowLayout::verticalSpacing() const
{
    return m_vSpacing;
}

Qt::Orientations ExtensionFlowLayout::expandingDirections() const
{
    return Qt::Horizontal;
}

bool ExtensionFlowLayout::hasHeightForWidth() const
{
    return true;
}

int ExtensionFlowLayout::heightForWidth(int width) const
{
    return doLayout(QRect(0, 0, width, 0), true);
}

int ExtensionFlowLayout::count() const
{
    return m_items.size();
}

QLayoutItem* ExtensionFlowLayout::itemAt(int index) const
{
    if (index < 0 || index >= m_items.size()) {
        return nullptr;
    }
    return m_items.at(index);
}

QLayoutItem* ExtensionFlowLayout::takeAt(int index)
{
    if (index < 0 || index >= m_items.size()) {
        return nullptr;
    }
    return m_items.takeAt(index);
}

QSize ExtensionFlowLayout::minimumSize() const
{
    QSize size;
    for (QLayoutItem* item : m_items) {
        if (!item || item->isEmpty()) {
            continue;
        }
        const QSize itemMin = item->minimumSize();
        size = size.expandedTo(itemMin);
    }
    const QMargins margins = contentsMargins();
    size += QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
    return size;
}

QSize ExtensionFlowLayout::sizeHint() const
{
    QSize size;
    for (QLayoutItem* item : m_items) {
        if (!item || item->isEmpty()) {
            continue;
        }
        const QSize itemHint = item->sizeHint();
        size = size.expandedTo(itemHint);
    }
    const QMargins margins = contentsMargins();
    size += QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
    return size;
}

void ExtensionFlowLayout::setGeometry(const QRect& rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, false);
}

int ExtensionFlowLayout::doLayout(const QRect& rect, bool testOnly) const
{
    const QMargins margins = contentsMargins();
    const QRect area = rect.adjusted(margins.left(), margins.top(), -margins.right(),
                                     -margins.bottom());
    int x = area.x();
    int y = area.y();
    int lineHeight = 0;
    for (QLayoutItem* item : m_items) {
        if (!item || item->isEmpty()) {
            continue;
        }
        QSize hint = item->sizeHint();
        if (item->hasHeightForWidth()) {
            const int itemHeight = item->heightForWidth(area.width());
            if (itemHeight > 0) {
                hint.setHeight(itemHeight);
            }
        }
        if (x > area.x() && x + hint.width() > area.right() + 1) {
            x = area.x();
            y += lineHeight + m_vSpacing;
            lineHeight = 0;
        }
        if (!testOnly) {
            item->setGeometry(QRect(QPoint(x, y), hint));
        }
        x += hint.width() + m_hSpacing;
        lineHeight = qMax(lineHeight, hint.height());
    }
    return y + lineHeight - rect.y() + margins.bottom();
}

// ---------------- ExtensionCardDelegate ----------------

ExtensionCardDelegate::ExtensionCardDelegate(QObject* parent)
    : QStyledItemDelegate(parent)
    , m_colors(extensionUiColors(makeThemeById(defaultLightThemeId())))
{
}

void ExtensionCardDelegate::setColors(const ExtensionUiColors& colors)
{
    m_colors = colors;
}

void ExtensionCardDelegate::setRowHeight(int height)
{
    m_rowHeight = qMax(44, height);
}

QSize ExtensionCardDelegate::sizeHint(const QStyleOptionViewItem& option,
                                      const QModelIndex& index) const
{
    Q_UNUSED(option);
    Q_UNUSED(index);
    return QSize(200, m_rowHeight);
}

void ExtensionCardDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                                  const QModelIndex& index) const
{
    if (!painter || !index.isValid()) {
        return;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::TextAntialiasing, true);

    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;
    const bool focused = option.state & QStyle::State_HasFocus;
    const QRectF card = QRectF(option.rect).adjusted(3.0, 3.0, -3.0, -3.0);

    QColor cardBg = m_colors.panelBg;
    if (selected) {
        cardBg = m_colors.accentSoftBg;
    } else if (hovered) {
        cardBg = m_colors.hover;
    }
    painter->setPen(Qt::NoPen);
    painter->setBrush(cardBg);
    painter->drawRoundedRect(card, 8.0, 8.0);
    if (selected) {
        painter->setPen(QPen(m_colors.accent, 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
    }

    const QString title = index.data(ExtensionCardRole::Title).toString();
    const QString subtitle = index.data(ExtensionCardRole::Subtitle).toString();
    const QString footer = index.data(ExtensionCardRole::Footer).toString();
    const QString badge = index.data(ExtensionCardRole::Badge).toString();
    const QString badgeTone = index.data(ExtensionCardRole::BadgeTone).toString();
    QString initial = index.data(ExtensionCardRole::Initial).toString().trimmed();
    if (initial.isEmpty()) {
        initial = title.trimmed().isEmpty() ? QStringLiteral("?") : title.trimmed().left(1);
    }
    initial = initial.left(1).toUpper();

    const QFont baseFont = option.font;
    QFont titleFont = baseFont;
    titleFont.setBold(true);
    QFont smallFont = baseFont;
    if (smallFont.pointSize() > 0) {
        smallFont.setPointSize(qMax(8, smallFont.pointSize() - 1));
    }

    // 首字母头像
    const QRectF avatar(card.left() + 10.0, card.top() + 11.0, 34.0, 34.0);
    painter->setPen(selected ? QPen(m_colors.accent, 1.0) : QPen(m_colors.border, 1.0));
    painter->setBrush(selected ? m_colors.accent : m_colors.hover);
    painter->drawEllipse(avatar);
    painter->setFont(titleFont);
    painter->setPen(selected ? m_colors.accentText : m_colors.accentOnPanel);
    painter->drawText(avatar, int(Qt::AlignCenter), initial);

    // 徽标
    const QFontMetrics badgeFm(titleFont);
    const int badgeH = qMax(20, badgeFm.height() + 6);
    const int badgeW = badge.isEmpty() ? 0 : badgeFm.horizontalAdvance(badge) + 18;
    const QRectF badgeRect(card.right() - badgeW - 8.0, card.top() + 10.0, badgeW, badgeH);
    QColor badgeFg = m_colors.mutedOnPanel;
    QColor badgeBg = m_colors.hover;
    QColor badgeBorder = m_colors.border;
    if (badgeTone == QStringLiteral("success") || badgeTone == QStringLiteral("enabled")) {
        badgeFg = m_colors.successFg;
        badgeBg = compositeOver(m_colors.successBgCss, cardBg);
        badgeBorder = compositeOver(m_colors.successBorderCss, cardBg);
    } else if (badgeTone == QStringLiteral("error")) {
        badgeFg = m_colors.errorFg;
        badgeBg = compositeOver(m_colors.errorBgCss, cardBg);
        badgeBorder = compositeOver(m_colors.errorBorderCss, cardBg);
    } else if (badgeTone == QStringLiteral("warning")) {
        badgeFg = m_colors.warningFg;
        badgeBg = compositeOver(m_colors.warningBgCss, cardBg);
        badgeBorder = compositeOver(m_colors.warningBorderCss, cardBg);
    } else if (badgeTone == QStringLiteral("info") || badgeTone == QStringLiteral("update")) {
        badgeFg = m_colors.accentOnSoft;
        badgeBg = compositeOver(m_colors.accentSoft, cardBg);
        badgeBorder = compositeOver(m_colors.accentBorder, cardBg);
    }
    if (!badge.isEmpty()) {
        painter->setPen(QPen(badgeBorder, 1.0));
        painter->setBrush(badgeBg);
        painter->drawRoundedRect(badgeRect, 10.0, 10.0);
        painter->setFont(titleFont);
        painter->setPen(badgeFg);
        painter->drawText(badgeRect, int(Qt::AlignCenter), badge);
    }

    const QColor titleColor = selected ? m_colors.accentOnSoft : m_colors.text;
    const QColor minorColor = selected ? m_colors.accentOnSoft : m_colors.mutedOnPanel;

    const qreal textLeft = avatar.right() + 10.0;
    const qreal textRight = badge.isEmpty() ? card.right() - 10.0 : badgeRect.left() - 8.0;
    const qreal textWidth = qMax<qreal>(20.0, textRight - textLeft);

    const QFontMetrics titleFm(titleFont);
    const QFontMetrics smallFm(smallFont);
    const int lineTitle = titleFm.height();
    const int lineSmall = smallFm.height();
    const int gaps = 2;
    const int totalH = lineTitle + (subtitle.isEmpty() ? 0 : lineSmall)
        + (footer.isEmpty() ? 0 : lineSmall) + (subtitle.isEmpty() ? 0 : gaps)
        + (footer.isEmpty() ? 0 : gaps);
    qreal y = card.top() + qMax<qreal>(8.0, (card.height() - totalH) / 2.0);

    painter->setFont(titleFont);
    painter->setPen(titleColor);
    if (!title.isEmpty()) {
        painter->drawText(QRectF(textLeft, y, textWidth, lineTitle),
                          int(Qt::AlignLeft | Qt::AlignVCenter),
                          titleFm.elidedText(title, Qt::ElideRight, int(textWidth)));
    }
    y += lineTitle;
    if (!subtitle.isEmpty()) {
        y += gaps;
        painter->setFont(smallFont);
        painter->setPen(minorColor);
        painter->drawText(QRectF(textLeft, y, textWidth, lineSmall),
                          int(Qt::AlignLeft | Qt::AlignVCenter),
                          smallFm.elidedText(subtitle, Qt::ElideRight, int(textWidth)));
        y += lineSmall;
    }
    if (!footer.isEmpty()) {
        y += gaps;
        painter->setFont(smallFont);
        painter->setPen(minorColor);
        painter->drawText(QRectF(textLeft, y, textWidth, lineSmall),
                          int(Qt::AlignLeft | Qt::AlignVCenter),
                          smallFm.elidedText(footer, Qt::ElideRight, int(textWidth)));
    }

    if (focused) {
        painter->setPen(QPen(m_colors.accent, 2.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(card.adjusted(1.0, 1.0, -1.0, -1.0), 7.0, 7.0);
    }
    painter->restore();
}

// ---------------- ElidedLabel ----------------

ElidedLabel::ElidedLabel(QWidget* parent)
    : QLabel(parent)
{
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setTextFormat(Qt::PlainText);
    setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    setMinimumHeight(fontMetrics().height() + 4);
}

ElidedLabel::ElidedLabel(const QString& text, QWidget* parent)
    : ElidedLabel(parent)
{
    setFullText(text);
}

void ElidedLabel::setFullText(const QString& text)
{
    m_fullText = text;
    QLabel::setText(text);
    setToolTip(text);
    setAccessibleName(text);
    updateGeometry();
    update();
}

QString ElidedLabel::fullText() const
{
    return m_fullText;
}

void ElidedLabel::setElideMode(Qt::TextElideMode mode)
{
    m_elideMode = mode;
    update();
}

void ElidedLabel::setTextColor(const QColor& color)
{
    m_textColor = color;
    update();
}

QColor ElidedLabel::textColor() const
{
    return m_textColor;
}

QSize ElidedLabel::sizeHint() const
{
    const QFontMetrics fm(font());
    return QSize(fm.horizontalAdvance(m_fullText) + 4, fm.height() + 4);
}

QSize ElidedLabel::minimumSizeHint() const
{
    const QFontMetrics fm(font());
    return QSize(48, fm.height() + 4);
}

void ElidedLabel::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    QColor color = m_textColor.isValid() ? m_textColor : palette().color(foregroundRole());
    if (!isEnabled()) {
        color.setAlpha(150);
    }
    painter.setPen(color);
    painter.setFont(font());
    const QRect rect = contentsRect();
    const QString shown = fontMetrics().elidedText(m_fullText, m_elideMode, rect.width());
    painter.drawText(rect, int(Qt::AlignLeft | Qt::AlignVCenter), shown);
}

// ---------------- ExtensionCheckBox ----------------

ExtensionCheckBox::ExtensionCheckBox(QWidget* parent)
    : QCheckBox(parent)
    , m_colors(extensionUiColors(makeThemeById(defaultLightThemeId())))
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setMinimumHeight(30);
}

ExtensionCheckBox::ExtensionCheckBox(const QString& text, QWidget* parent)
    : ExtensionCheckBox(parent)
{
    setText(text);
}

void ExtensionCheckBox::setSwitchStyle(bool isSwitch)
{
    if (m_switchStyle == isSwitch) {
        return;
    }
    m_switchStyle = isSwitch;
    updateGeometry();
    update();
}

void ExtensionCheckBox::setColors(const ExtensionUiColors& colors)
{
    m_colors = colors;
    updateGeometry();
    update();
}

QSize ExtensionCheckBox::sizeHint() const
{
    const QFontMetrics fm(font());
    const int indicatorWidth = m_switchStyle ? 40 : 18;
    const int gap = m_switchStyle ? 10 : 8;
    return QSize(indicatorWidth + gap + fm.horizontalAdvance(text()) + 8,
                 qMax(m_switchStyle ? 32 : 30, fm.height() + 10));
}

QSize ExtensionCheckBox::minimumSizeHint() const
{
    const QFontMetrics fm(font());
    return QSize(m_switchStyle ? 64 : 40, qMax(m_switchStyle ? 30 : 28, fm.height() + 8));
}

bool ExtensionCheckBox::hitButton(const QPoint& pos) const
{
    return rect().contains(pos);
}

void ExtensionCheckBox::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const bool checked = isChecked();
    const bool hovered = underMouse();
    const int h = height();
    const int w = width();

    if (m_switchStyle) {
        const QRectF track(2.0, (h - 22.0) / 2.0, 40.0, 22.0);
        const QRectF knob(checked ? track.right() - 19.0 : track.left() + 3.0, track.center().y() - 8.0,
                          16.0, 16.0);
        QColor trackColor = checked ? m_colors.accent : (hovered ? m_colors.selection : m_colors.hover);
        if (!isEnabled()) {
            trackColor = checked ? m_colors.mutedOnPanel : m_colors.hover;
        }
        painter.setPen(QPen(checked ? trackColor : m_colors.border, 1.0));
        painter.setBrush(trackColor);
        painter.drawRoundedRect(track, 11.0, 11.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(checked ? m_colors.accentText : m_colors.mutedOnPanel);
        painter.drawEllipse(knob);
    } else {
        const QRectF box(2.0, (h - 18.0) / 2.0, 18.0, 18.0);
        QColor fill = checked ? m_colors.accent : m_colors.editorBg;
        if (!isEnabled()) {
            fill = checked ? m_colors.mutedOnPanel : m_colors.windowBg;
        }
        painter.setPen(QPen(checked ? m_colors.accent : m_colors.border, 1.0));
        painter.setBrush(fill);
        painter.drawRoundedRect(box, 5.0, 5.0);
        if (checked) {
            QPen checkPen(m_colors.accentText, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(checkPen);
            QPainterPath path;
            path.moveTo(box.left() + 4.5, box.top() + 9.0);
            path.lineTo(box.left() + 8.0, box.top() + 12.5);
            path.lineTo(box.left() + 13.5, box.top() + 5.5);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }
    }

    const int indicatorWidth = m_switchStyle ? 40 : 18;
    const int gap = m_switchStyle ? 10 : 8;
    const QRect textRect(indicatorWidth + 2 + gap, 0, w - indicatorWidth - gap - 4, h);
    QFont textFont = font();
    if (m_switchStyle && checked) {
        textFont.setBold(true);
    }
    QColor textColor = isEnabled() ? m_colors.text : m_colors.mutedOnWindow;
    if (hovered && isEnabled()) {
        textColor = m_colors.accentOnPanel;
    }
    painter.setFont(textFont);
    painter.setPen(textColor);
    const QFontMetrics fm(textFont);
    const QString shown = fm.elidedText(text(), Qt::ElideRight, qMax(0, textRect.width()));
    painter.drawText(textRect, int(Qt::AlignLeft | Qt::AlignVCenter), shown);

    if (hasFocus()) {
        QPen focusPen(m_colors.accentOnPanel, 2.0);
        painter.setPen(focusPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0), 6.0, 6.0);
    }
}

} // namespace qingmo
