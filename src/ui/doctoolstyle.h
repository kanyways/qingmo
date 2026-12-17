// QingMo - 文档工具对话框共用样式 token 与基础 QSS 生成（内部头文件，无 moc）
#pragma once

#include "theme.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QPolygonF>
#include <QStandardPaths>
#include <QString>

namespace qingmo {
namespace doctoolstyle {

inline QColor fallbackColor(const QColor& color, const QColor& fallback)
{
    return color.isValid() ? color : fallback;
}

inline QColor blendColors(const QColor& a, const QColor& b, qreal t)
{
    const qreal k = qBound(0.0, t, 1.0);
    const QColor ca = a.toRgb();
    const QColor cb = b.toRgb();
    return QColor(qRound(ca.red() * (1.0 - k) + cb.red() * k),
                  qRound(ca.green() * (1.0 - k) + cb.green() * k),
                  qRound(ca.blue() * (1.0 - k) + cb.blue() * k));
}

inline QString hexColor(const QColor& color)
{
    return color.name(QColor::HexRgb);
}

/**
 * 生成并缓存复选框选中态对勾位图（Qt QSS 不支持数据 URI），返回 `image: url(...)` 规则。
 * 写入失败时返回空串（选中态仍保留强调色底）。
 */
inline QString checkGlyphImageRule(const QColor& color)
{
    if (!color.isValid() || !QCoreApplication::instance()) {
        return QString();
    }
    QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheRoot.isEmpty()) {
        cacheRoot = QDir::tempPath() + QStringLiteral("/qingmo-cache");
    }
    const QString glyphDir = QDir(cacheRoot).filePath(QStringLiteral("glyphs"));
    if (!QDir().mkpath(glyphDir)) {
        return QString();
    }
    const QString filePath =
        QDir(glyphDir).filePath(QStringLiteral("check-%1.png").arg(color.name(QColor::HexRgb).mid(1)));
    if (!QFileInfo::exists(filePath)) {
        QImage image(32, 32, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF({QPointF(7.0, 16.5), QPointF(13.5, 23.0), QPointF(25.0, 10.5)}));
        painter.end();
        const QString tempPath = filePath + QStringLiteral(".tmp%1").arg(QCoreApplication::applicationPid());
        if (image.save(tempPath, "PNG")) {
            QFile::remove(filePath);
            QFile::rename(tempPath, filePath);
        }
    }
    if (!QFileInfo::exists(filePath)) {
        return QString();
    }
    return QStringLiteral("image: url(\"%1\");").arg(QDir::cleanPath(filePath));
}

inline QColor blurBorder(const QColor& border, const QColor& background)
{
    // 让卡片边线比通用边框更柔和但仍可辨识
    return blendColors(border, background, 0.30);
}

inline QColor blurAccent(const QColor& accent, const QColor& background)
{
    return blendColors(accent, background, 0.55);
}

/** 由 Theme 推导的对话框配色 token（所有文本/重要图形对比度经 ensureContrast 校验）。 */
struct Tokens {
    bool dark = false;
    QColor windowBg;
    QColor panelBg;
    QColor cardBg;
    QColor cardBorder;
    QColor border;
    QColor text;
    QColor muted;
    QColor disabledText;
    QColor accent;
    QColor accentText;
    QColor accentHover;
    QColor accentSoft;
    QColor accentBorder;
    QColor selectionText;
    QColor hover;
    QColor pressed;
    QColor editorBg;
    QColor editorText;
    QColor error;
    QColor errorSoft;
    QColor errorBorder;
    QColor warning;
    QColor warningSoft;
    QColor warningBorder;
    QColor rowAlt;
    QColor focusRing;
    QColor scrollHandle;
};

inline Tokens makeTokens(const Theme& theme)
{
    Tokens k;
    k.dark = theme.dark;
    const QColor textFallback = theme.dark ? QColor(230, 233, 237) : QColor(31, 35, 40);
    const QColor mutedFallback = theme.dark ? QColor(139, 147, 161) : QColor(103, 111, 121);
    k.windowBg = fallbackColor(theme.windowBg, theme.dark ? QColor(15, 17, 21) : QColor(244, 245, 247));
    k.panelBg = fallbackColor(theme.panelBg, theme.dark ? QColor(22, 24, 29) : QColor(255, 255, 255));
    k.cardBg = fallbackColor(theme.panelBg, k.windowBg);
    if (k.cardBg == k.windowBg || contrastRatio(k.cardBg, k.windowBg) < 1.08) {
        k.cardBg = blendColors(k.windowBg, QColor(255, 255, 255), theme.dark ? 0.06 : 0.65);
    }
    k.border = fallbackColor(theme.border, theme.dark ? QColor(37, 42, 50) : QColor(227, 229, 232));
    k.cardBorder = blurBorder(k.border, k.cardBg);
    k.editorBg = fallbackColor(theme.editorBg, k.panelBg);
    k.editorText = ensureContrast(fallbackColor(theme.editorText, fallbackColor(theme.text, textFallback)),
                                  k.editorBg, 4.5);
    auto bothBgs = [&](const QColor& fg) {
        return ensureContrast(ensureContrast(fg, k.windowBg, 4.5), k.cardBg, 4.5);
    };
    k.text = bothBgs(fallbackColor(theme.text, textFallback));
    k.muted = bothBgs(fallbackColor(theme.muted, mutedFallback));
    k.disabledText = ensureContrast(blendColors(k.muted, k.windowBg, 0.35), k.windowBg, 3.0);
    k.accent = fallbackColor(theme.accent, theme.dark ? QColor(91, 192, 218) : QColor(8, 93, 194));
    k.accentText = contrastRatio(QColor(255, 255, 255), k.accent)
                           >= contrastRatio(QColor(16, 18, 20), k.accent)
                       ? QColor(255, 255, 255)
                       : QColor(16, 18, 20);
    k.accentHover = blendColors(k.accent, theme.dark ? QColor(255, 255, 255) : QColor(0, 0, 0), 0.12);
    k.accentSoft = blendColors(k.windowBg, k.accent, theme.dark ? 0.24 : 0.14);
    k.accentBorder = blendColors(k.accent, k.border, 0.45);
    k.selectionText = ensureContrast(k.text, k.accentSoft, 4.5);
    k.hover = fallbackColor(theme.hover, blendColors(k.windowBg, k.text, theme.dark ? 0.09 : 0.06));
    k.pressed = fallbackColor(theme.selection, blendColors(k.windowBg, k.accent, theme.dark ? 0.30 : 0.22));
    k.errorSoft = blendColors(k.windowBg, theme.dark ? QColor(255, 138, 128) : QColor(180, 35, 24),
                              theme.dark ? 0.16 : 0.08);
    k.error = ensureContrast(ensureContrast(theme.dark ? QColor(255, 138, 128) : QColor(180, 35, 24),
                                            k.windowBg, 4.5),
                             k.errorSoft, 4.5);
    k.errorSoft = blendColors(k.windowBg, k.error, theme.dark ? 0.16 : 0.08);
    k.errorBorder = blendColors(k.windowBg, k.error, 0.45);
    k.warningSoft = blendColors(k.windowBg, theme.dark ? QColor(242, 196, 109) : QColor(138, 83, 0),
                                theme.dark ? 0.14 : 0.10);
    k.warning = ensureContrast(ensureContrast(theme.dark ? QColor(242, 196, 109) : QColor(138, 83, 0),
                                              k.windowBg, 4.5),
                               k.warningSoft, 4.5);
    k.warningSoft = blendColors(k.windowBg, k.warning, theme.dark ? 0.14 : 0.10);
    k.warningBorder = blendColors(k.windowBg, k.warning, 0.45);
    k.rowAlt = blendColors(k.panelBg, k.windowBg, 0.5);
    k.focusRing = ensureContrast(k.accent, k.windowBg, 3.0);
    k.scrollHandle = blendColors(k.border, k.text, 0.28);
    return k;
}

/** 把主题配色写入对话框 QPalette，使 Fusion 默认绘制的复选框/单选框/下拉箭头在亮暗主题下可读。 */
inline void applyPalette(QWidget* widget, const Tokens& k)
{
    if (!widget) {
        return;
    }
    QPalette pal = widget->palette();
    pal.setColor(QPalette::Window, k.windowBg);
    pal.setColor(QPalette::WindowText, k.text);
    pal.setColor(QPalette::Base, k.editorBg);
    pal.setColor(QPalette::AlternateBase, k.rowAlt);
    pal.setColor(QPalette::Text, k.editorText);
    pal.setColor(QPalette::Button, k.panelBg);
    pal.setColor(QPalette::ButtonText, k.text);
    pal.setColor(QPalette::Highlight, k.accent);
    pal.setColor(QPalette::HighlightedText, k.accentText);
    pal.setColor(QPalette::ToolTipBase, k.panelBg);
    pal.setColor(QPalette::ToolTipText, k.text);
    pal.setColor(QPalette::Mid, k.border);
    pal.setColor(QPalette::Dark, k.border);
    pal.setColor(QPalette::Light, k.cardBg);
    pal.setColor(QPalette::PlaceholderText, k.muted);
    pal.setColor(QPalette::Disabled, QPalette::Text, k.muted);
    pal.setColor(QPalette::Disabled, QPalette::WindowText, k.muted);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, k.muted);
    widget->setPalette(pal);
}

/** 对话框基础 QSS（作用域限定在 QDialog#<dialogName> 及其子控件，不污染全局样式）。 */
inline QString baseStyleSheet(const QString& dialogName, const Tokens& k)
{
    const QString d = QStringLiteral("QDialog#") + dialogName;
    QString qss;
    qss += QStringLiteral("%1 { background-color: %2; color: %3; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.text));
    qss += QStringLiteral("%1 QLabel { background: transparent; color: %2; }\n").arg(d, hexColor(k.text));
    qss += QStringLiteral("%1 QLabel[role=\"muted\"] { color: %2; }\n").arg(d, hexColor(k.muted));
    qss += QStringLiteral("%1 QLabel[role=\"title\"] { color: %2; font-size: 15pt; font-weight: 600; }\n")
               .arg(d, hexColor(k.text));
    qss += QStringLiteral("%1 QLabel[role=\"section\"] { color: %2; font-size: 9pt; font-weight: 600; }\n")
               .arg(d, hexColor(k.muted));
    qss += QStringLiteral("%1 QLabel[role=\"error\"] { color: %2; font-weight: 600; }\n")
               .arg(d, hexColor(k.error));
    qss += QStringLiteral("%1 QLabel[role=\"warning\"] { color: %2; }\n").arg(d, hexColor(k.warning));
    qss += QStringLiteral("%1 QLabel[role=\"info\"] { color: %2; }\n").arg(d, hexColor(k.muted));
    qss += QStringLiteral("%1 QFrame[card=\"true\"] { background-color: %2; border: 1px solid %3; border-radius: 12px; }\n")
               .arg(d, hexColor(k.cardBg), hexColor(k.cardBorder));
    qss += QStringLiteral("%1 QFrame[role=\"banner-error\"] { background-color: %2; border: 1px solid %3; border-radius: 8px; }\n")
               .arg(d, hexColor(k.errorSoft), hexColor(k.errorBorder));
    qss += QStringLiteral("%1 QFrame[role=\"banner-warning\"] { background-color: %2; border: 1px solid %3; border-radius: 8px; }\n")
               .arg(d, hexColor(k.warningSoft), hexColor(k.warningBorder));
    qss += QStringLiteral("%1 QLineEdit, %1 QComboBox { background-color: %2; color: %3; border: 1px solid %4; "
                          "border-radius: 7px; padding: 5px 9px; min-height: 20px; selection-background-color: %5; "
                          "selection-color: %6; }\n")
               .arg(d, hexColor(k.editorBg), hexColor(k.editorText), hexColor(k.border),
                    hexColor(k.accent), hexColor(k.accentText));
    qss += QStringLiteral("%1 QLineEdit:hover, %1 QComboBox:hover { border-color: %2; }\n")
               .arg(d, hexColor(k.accentBorder));
    qss += QStringLiteral("%1 QLineEdit:focus, %1 QComboBox:focus, %1 QComboBox:on { border: 2px solid %2; padding: 4px 8px; }\n")
               .arg(d, hexColor(k.focusRing));
    qss += QStringLiteral("%1 QLineEdit:disabled, %1 QComboBox:disabled { background-color: %2; color: %3; border-color: %4; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.muted), hexColor(k.border));
    qss += QStringLiteral("%1 QComboBox::drop-down { border: none; width: 22px; }\n").arg(d);
    qss += QStringLiteral("%1 QComboBox QAbstractItemView { background-color: %2; color: %3; border: 1px solid %4; "
                          "border-radius: 6px; padding: 4px; outline: 0; selection-background-color: %5; "
                          "selection-color: %6; }\n")
               .arg(d, hexColor(k.panelBg), hexColor(k.text), hexColor(k.border),
                    hexColor(k.accentSoft), hexColor(k.selectionText));
    qss += QStringLiteral("%1 QSpinBox { background-color: %2; color: %3; border: 1px solid %4; border-radius: 7px; "
                          "padding: 4px 8px; min-height: 22px; selection-background-color: %5; selection-color: %6; }\n")
               .arg(d, hexColor(k.editorBg), hexColor(k.editorText), hexColor(k.border),
                    hexColor(k.accent), hexColor(k.accentText));
    qss += QStringLiteral("%1 QSpinBox:focus { border: 2px solid %2; padding: 3px 7px; }\n")
               .arg(d, hexColor(k.focusRing));
    qss += QStringLiteral("%1 QSpinBox:disabled { background-color: %2; color: %3; border-color: %4; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.muted), hexColor(k.border));
    qss += QStringLiteral("%1 QPushButton { background-color: %2; color: %3; border: 1px solid %4; "
                          "border-radius: 8px; padding: 6px 16px; min-height: 20px; }\n")
               .arg(d, hexColor(k.panelBg), hexColor(k.text), hexColor(k.border));
    qss += QStringLiteral("%1 QPushButton:hover { background-color: %2; }\n").arg(d, hexColor(k.hover));
    qss += QStringLiteral("%1 QPushButton:pressed { background-color: %2; }\n").arg(d, hexColor(k.pressed));
    qss += QStringLiteral("%1 QPushButton:focus { border: 2px solid %2; padding: 5px 15px; }\n")
               .arg(d, hexColor(k.focusRing));
    qss += QStringLiteral("%1 QPushButton:disabled { background-color: %2; color: %3; border-color: %4; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.muted), hexColor(k.border));
    qss += QStringLiteral("%1 QPushButton[primary=\"true\"] { background-color: %2; color: %3; border-color: %2; "
                          "font-weight: 600; }\n")
               .arg(d, hexColor(k.accent), hexColor(k.accentText));
    qss += QStringLiteral("%1 QPushButton[primary=\"true\"]:hover { background-color: %2; border-color: %2; }\n")
               .arg(d, hexColor(k.accentHover));
    qss += QStringLiteral("%1 QPushButton[primary=\"true\"]:pressed { background-color: %2; border-color: %2; }\n")
               .arg(d, hexColor(k.accentHover));
    qss += QStringLiteral("%1 QPushButton[primary=\"true\"]:focus { border: 2px solid %2; padding: 5px 15px; }\n")
               .arg(d, hexColor(k.text));
    qss += QStringLiteral("%1 QPushButton[primary=\"true\"]:disabled { background-color: %2; color: %3; border-color: %4; }\n")
               .arg(d, hexColor(blurAccent(k.accent, k.windowBg)), hexColor(k.muted), hexColor(k.border));
    qss += QStringLiteral("%1 QCheckBox, %1 QRadioButton { color: %2; spacing: 7px; background: transparent; }\n")
               .arg(d, hexColor(k.text));
    qss += QStringLiteral("%1 QCheckBox:disabled, %1 QRadioButton:disabled { color: %2; }\n")
               .arg(d, hexColor(k.disabledText));
    qss += QStringLiteral("%1 QCheckBox:focus, %1 QRadioButton:focus { color: %2; }\n")
               .arg(d, hexColor(k.text));
    const QString checkImage = checkGlyphImageRule(k.accentText);
    qss += QStringLiteral("%1 QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid %2; "
                          "border-radius: 4px; background-color: %3; }\n")
               .arg(d, hexColor(k.border), hexColor(k.editorBg));
    qss += QStringLiteral("%1 QCheckBox::indicator:hover { border-color: %2; }\n")
               .arg(d, hexColor(k.accent));
    qss += QStringLiteral("%1 QCheckBox::indicator:focus { width: 12px; height: 12px; border: 2px solid %2; }\n")
               .arg(d, hexColor(k.focusRing));
    qss += QStringLiteral("%1 QCheckBox::indicator:checked { background-color: %2; border-color: %2; %3 }\n")
               .arg(d, hexColor(k.accent), checkImage);
    qss += QStringLiteral("%1 QCheckBox::indicator:checked:focus { width: 12px; height: 12px; "
                          "border: 2px solid %2; background-color: %3; %4 }\n")
               .arg(d, hexColor(k.focusRing), hexColor(k.accent), checkImage);
    qss += QStringLiteral("%1 QCheckBox::indicator:disabled { background-color: %2; border-color: %3; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.border));
    qss += QStringLiteral("%1 QCheckBox::indicator:checked:disabled { background-color: %2; border-color: %2; %3 }\n")
               .arg(d, hexColor(k.disabledText), checkImage);
    qss += QStringLiteral("%1 QRadioButton::indicator { width: 14px; height: 14px; border: 1px solid %2; "
                          "border-radius: 8px; background-color: %3; }\n")
               .arg(d, hexColor(k.border), hexColor(k.editorBg));
    qss += QStringLiteral("%1 QRadioButton::indicator:hover { border-color: %2; }\n")
               .arg(d, hexColor(k.accent));
    qss += QStringLiteral("%1 QRadioButton::indicator:focus { width: 12px; height: 12px; border: 2px solid %2; }\n")
               .arg(d, hexColor(k.focusRing));
    qss += QStringLiteral("%1 QRadioButton::indicator:checked { border: 1px solid %2; background-color: %3; "
                          "background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5, "
                          "stop:0 %2, stop:0.44 %2, stop:0.5 %3, stop:1 %3); }\n")
               .arg(d, hexColor(k.accent), hexColor(k.editorBg));
    qss += QStringLiteral("%1 QRadioButton::indicator:checked:focus { width: 12px; height: 12px; "
                          "border: 2px solid %2; background-color: %3; "
                          "background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5, "
                          "stop:0 %2, stop:0.44 %2, stop:0.5 %3, stop:1 %3); }\n")
               .arg(d, hexColor(k.focusRing), hexColor(k.editorBg));
    qss += QStringLiteral("%1 QRadioButton::indicator:disabled { background-color: %2; border-color: %3; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.border));
    qss += QStringLiteral("%1 QRadioButton::indicator:checked:disabled { border: 1px solid %2; background-color: %3; "
                          "background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5, "
                          "stop:0 %2, stop:0.44 %2, stop:0.5 %3, stop:1 %3); }\n")
               .arg(d, hexColor(k.disabledText), hexColor(k.editorBg));
    qss += QStringLiteral("%1 QTreeWidget, %1 QTableWidget { background-color: %2; alternate-background-color: %3; "
                          "color: %4; border: 1px solid %5; border-radius: 10px; padding: 3px; outline: 0; "
                          "selection-background-color: %6; selection-color: %7; }\n")
               .arg(d, hexColor(k.panelBg), hexColor(k.rowAlt), hexColor(k.text),
                    hexColor(k.cardBorder), hexColor(k.accentSoft), hexColor(k.selectionText));
    qss += QStringLiteral("%1 QTreeWidget:focus, %1 QTableWidget:focus { border: 2px solid %2; padding: 2px; }\n")
               .arg(d, hexColor(k.focusRing));
    qss += QStringLiteral("%1 QTreeWidget::item, %1 QTableWidget::item { padding: 5px 6px; }\n").arg(d);
    qss += QStringLiteral("%1 QTreeWidget::item:hover, %1 QTableWidget::item:hover { background-color: %2; }\n")
               .arg(d, hexColor(k.hover));
    qss += QStringLiteral("%1 QTreeWidget::item:selected, %1 QTableWidget::item:selected { background-color: %2; color: %3; }\n")
               .arg(d, hexColor(k.accentSoft), hexColor(k.selectionText));
    qss += QStringLiteral("%1 QHeaderView { background-color: transparent; border: none; }\n").arg(d);
    qss += QStringLiteral("%1 QHeaderView::section { background-color: %2; color: %3; border: none; "
                          "border-bottom: 1px solid %4; padding: 7px 8px; font-size: 9pt; font-weight: 600; }\n")
               .arg(d, hexColor(k.windowBg), hexColor(k.muted), hexColor(k.cardBorder));
    qss += QStringLiteral("%1 QTableCornerButton::section { background-color: %2; border: none; }\n")
               .arg(d, hexColor(k.windowBg));
    qss += QStringLiteral("%1 QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }\n").arg(d);
    qss += QStringLiteral("%1 QScrollBar::handle:vertical { background: %2; border-radius: 4px; min-height: 28px; }\n")
               .arg(d, hexColor(k.scrollHandle));
    qss += QStringLiteral("%1 QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }\n").arg(d);
    qss += QStringLiteral("%1 QScrollBar::handle:horizontal { background: %2; border-radius: 4px; min-width: 28px; }\n")
               .arg(d, hexColor(k.scrollHandle));
    qss += QStringLiteral("%1 QScrollBar::add-line, %1 QScrollBar::sub-line { width: 0; height: 0; background: transparent; }\n")
               .arg(d);
    qss += QStringLiteral("%1 QScrollBar::add-page, %1 QScrollBar::sub-page { background: transparent; }\n").arg(d);
    return qss;
}

} // namespace doctoolstyle
} // namespace qingmo
