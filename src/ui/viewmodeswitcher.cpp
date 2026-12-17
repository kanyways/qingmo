// QingMo - 视图模式分段切换控件实现
#include "ui/viewmodeswitcher.h"

#include <QAbstractAnimation>
#include <QButtonGroup>
#include <QColor>
#include <QEasingCurve>
#include <QEvent>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLayout>
#include <QPainter>
#include <QPalette>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QToolButton>
#include <QVariantAnimation>
#include <QtMath>

namespace qingmo {

namespace {

/** 不透明混色：base 与 overlay 按 alpha（0~1）线性混合。 */
QColor blendColor(const QColor& base, const QColor& overlay, qreal alpha)
{
    const qreal a = qBound(0.0, alpha, 1.0);
    return QColor::fromRgbF(base.redF() * (1.0 - a) + overlay.redF() * a,
                            base.greenF() * (1.0 - a) + overlay.greenF() * a,
                            base.blueF() * (1.0 - a) + overlay.blueF() * a);
}

/** 将可能带 alpha 的前景色合成到不透明背景上。 */
QColor composeOn(const QColor& color, const QColor& background)
{
    if (!color.isValid()) {
        return background;
    }
    if (color.alpha() == 255) {
        return color;
    }
    return blendColor(background, color, color.alphaF());
}

QString hexColor(const QColor& color)
{
    return color.name(QColor::HexRgb);
}

/** 是否要求减少动效（与 LoadingOverlay 相同的环境变量约定）。 */
bool prefersReducedMotion()
{
    const QByteArray value = qgetenv("QINGMO_REDUCE_MOTION").trimmed();
    if (value.isEmpty()) {
        return false;
    }
    return value == "1" || value.compare("true", Qt::CaseInsensitive) == 0
        || value.compare("on", Qt::CaseInsensitive) == 0
        || value.compare("yes", Qt::CaseInsensitive) == 0;
}

} // namespace

ViewModeSwitcher::ViewModeSwitcher(QWidget* parent)
    : QWidget(parent)
    , theme_(makeTheme(ThemeKind::Light))
{
    qRegisterMetaType<DocumentTab::ViewMode>("ViewMode");
    qRegisterMetaType<DocumentTab::ViewMode>("DocumentTab::ViewMode");
    qRegisterMetaType<DocumentTab::ViewMode>("qingmo::DocumentTab::ViewMode");
    setObjectName(QStringLiteral("ViewModeSwitcher"));
    setAttribute(Qt::WA_StyledBackground, true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFocusPolicy(Qt::NoFocus);
    setAccessibleName(QStringLiteral("视图模式切换"));
    setAccessibleDescription(
        QStringLiteral("分屏、纯源码、即时渲染、全预览四种视图模式；Ctrl+Alt+I 即时渲染，Ctrl+Alt+P 全预览"));

    QHBoxLayout* layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(1);

    group_ = new QButtonGroup(this);
    group_->setExclusive(true);

    splitButton_ = createButton(QStringLiteral("ViewModeSplitButton"), DocumentTab::ViewMode::Split,
                                QStringLiteral("分屏"));
    sourceButton_ = createButton(QStringLiteral("ViewModeSourceButton"),
                                 DocumentTab::ViewMode::SourceOnly, QStringLiteral("源码"));
    irButton_ = createButton(QStringLiteral("ViewModeIrButton"), DocumentTab::ViewMode::Ir,
                             QStringLiteral("即时"));
    previewButton_ = createButton(QStringLiteral("ViewModePreviewButton"),
                                  DocumentTab::ViewMode::PreviewOnly, QStringLiteral("预览"));

    layout->addWidget(splitButton_);
    layout->addWidget(sourceButton_);
    layout->addWidget(irButton_);
    layout->addWidget(previewButton_);

    splitButton_->setChecked(true);
    mode_ = DocumentTab::ViewMode::Split;
    updateButtonTexts();
    setTheme(theme_);
    indicatorAnim_ = new QVariantAnimation(this);
    indicatorAnim_->setDuration(230);
    indicatorAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(indicatorAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        const qreal t = value.toReal();
        auto lerp = [t](qreal a, qreal b) { return a + (b - a) * t; };
        indicatorRect_ = QRectF(lerp(animStartRect_.x(), animEndRect_.x()),
                                lerp(animStartRect_.y(), animEndRect_.y()),
                                lerp(animStartRect_.width(), animEndRect_.width()),
                                lerp(animStartRect_.height(), animEndRect_.height()));
        update();
    });
    connect(indicatorAnim_, &QVariantAnimation::finished, this, [this]() {
        indicatorRect_ = animEndRect_;
        update();
    });
    applyIndicatorImmediately();
}

ViewModeSwitcher::~ViewModeSwitcher() = default;

QToolButton* ViewModeSwitcher::createButton(const QString& objectName, DocumentTab::ViewMode mode,
                                            const QString& text)
{
    QToolButton* button = new QToolButton(this);
    button->setObjectName(objectName);
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    button->setText(text);
    QFont buttonFont = button->font();
    buttonFont.setPointSize(9);
    button->setFont(buttonFont);
    button->setMinimumHeight(24);
    button->installEventFilter(this);
    group_->addButton(button, static_cast<int>(mode));
    buttons_.append(button);

    connect(button, &QToolButton::clicked, this, [this, mode]() {
        const DocumentTab::ViewMode previous = mode_;
        mode_ = mode;
        updateIndicatorForMode(mode, mode != previous || isIndicatorAnimating());
        emit modeRequested(mode);
    });
    return button;
}

QToolButton* ViewModeSwitcher::button(DocumentTab::ViewMode mode) const
{
    switch (mode) {
    case DocumentTab::ViewMode::Split:
        return splitButton_;
    case DocumentTab::ViewMode::SourceOnly:
        return sourceButton_;
    case DocumentTab::ViewMode::Ir:
        return irButton_;
    case DocumentTab::ViewMode::PreviewOnly:
        return previewButton_;
    }
    return nullptr;
}

void ViewModeSwitcher::setMode(DocumentTab::ViewMode mode)
{
    const DocumentTab::ViewMode previous = mode_;
    mode_ = mode;
    if (group_) {
        QToolButton* target = button(mode);
        group_->setExclusive(false);
        for (QToolButton* candidate : buttons_) {
            QSignalBlocker blocker(candidate);
            candidate->setChecked(candidate == target);
        }
        group_->setExclusive(true);
    }
    updateIndicatorForMode(mode, mode != previous || isIndicatorAnimating());
}

void ViewModeSwitcher::setIrAvailable(bool available)
{
    if (irAvailable_ == available && irButton_
        && irButton_->property("unavailable").toBool() == !available) {
        return;
    }
    irAvailable_ = available;
    updateButtonTexts();
    if (irButton_) {
        refreshButtonPolish(irButton_);
    }
}

void ViewModeSwitcher::refreshButtonPolish(QToolButton* button)
{
    if (!button) {
        return;
    }
    if (QStyle* s = button->style()) {
        s->unpolish(button);
        s->polish(button);
    }
    button->update();
}

void ViewModeSwitcher::updateButtonTexts()
{
    if (splitButton_) {
        splitButton_->setText(QStringLiteral("分屏"));
        splitButton_->setToolTip(QStringLiteral("分屏模式：源码编辑 + 实时预览\nCtrl+Shift+E 切换预览显示"));
        splitButton_->setAccessibleName(QStringLiteral("分屏模式（Ctrl+Shift+E 切换预览显示）"));
    }
    if (sourceButton_) {
        sourceButton_->setText(QStringLiteral("源码"));
        sourceButton_->setToolTip(QStringLiteral("纯源码模式：仅源码编辑区，隐藏预览"));
        sourceButton_->setAccessibleName(QStringLiteral("纯源码模式"));
    }
    if (irButton_) {
        irButton_->setText(QStringLiteral("即时"));
        if (irAvailable_) {
            irButton_->setToolTip(QStringLiteral("即时渲染模式：点击块编辑 Markdown 原文\n快捷键 Ctrl+Alt+I"));
            irButton_->setAccessibleName(QStringLiteral("即时渲染模式（Ctrl+Alt+I）"));
        } else {
            irButton_->setToolTip(
                QStringLiteral("即时渲染模式（当前文档暂不支持）\n快捷键 Ctrl+Alt+I，点击查看原因"));
            irButton_->setAccessibleName(QStringLiteral("即时渲染模式（Ctrl+Alt+I，当前文档暂不支持）"));
        }
        irButton_->setProperty("unavailable", !irAvailable_);
    }
    if (previewButton_) {
        previewButton_->setText(QStringLiteral("预览"));
        previewButton_->setToolTip(QStringLiteral("全预览模式：仅显示渲染预览\n快捷键 Ctrl+Alt+P"));
        previewButton_->setAccessibleName(QStringLiteral("全预览模式（Ctrl+Alt+P）"));
    }
    for (QToolButton* button : buttons_) {
        button->setAccessibleDescription(button->toolTip());
    }
}

void ViewModeSwitcher::setTheme(const Theme& theme)
{
    theme_ = theme;
    applyThemeToButtons();
    updateButtonTexts();
    // 控件首次显示前可能连续设置主题（构造默认亮色 → 应用暗色），
    // 显式重抛光自身与分段按钮，确保 QStyleSheetStyle 立即采用最新样式表。
    if (QStyle* widgetStyle = style()) {
        widgetStyle->unpolish(this);
        widgetStyle->polish(this);
    }
    for (QToolButton* button : buttons_) {
        if (QStyle* buttonStyle = button->style()) {
            buttonStyle->unpolish(button);
            buttonStyle->polish(button);
        }
    }
    update();
}

void ViewModeSwitcher::applyThemeToButtons()
{
    const QColor panelBg = theme_.panelBg.isValid()
        ? theme_.panelBg
        : (theme_.windowBg.isValid() ? theme_.windowBg : QColor(QStringLiteral("#F6F8FA")));
    const QColor textColor = theme_.text.isValid() ? composeOn(theme_.text, panelBg)
                                                   : QColor(QStringLiteral("#1F2328"));
    const QColor accent = theme_.accent.isValid() ? composeOn(theme_.accent, panelBg)
                                                  : QColor(QStringLiteral("#1F6FEB"));
    const QColor border = theme_.border.isValid() ? composeOn(theme_.border, panelBg)
                                                  : blendColor(panelBg, textColor, 0.18);
    const QColor muted = theme_.muted.isValid() ? composeOn(theme_.muted, panelBg)
                                                : blendColor(panelBg, textColor, 0.62);

    const QColor normalBg = panelBg;
    const QColor normalFg = ensureContrast(textColor, normalBg, 4.5);
    const QColor hoverBg = composeOn(
        theme_.hover.isValid() ? theme_.hover : blendColor(panelBg, textColor, 0.08), panelBg);
    const QColor hoverFg = ensureContrast(textColor, hoverBg, 4.5);
    const QColor pressedBg = composeOn(
        theme_.selection.isValid() ? theme_.selection : blendColor(panelBg, accent, 0.20), panelBg);
    const QColor pressedFg = ensureContrast(textColor, pressedBg, 4.5);
    const QColor checkedBg = blendColor(panelBg, accent, 0.15);
    const QColor checkedHoverBg = blendColor(panelBg, accent, 0.26);
    const QColor accentBorder = blendColor(panelBg, accent, 0.42);
    const QColor focusColor = ensureContrast(accent, panelBg, 3.0);
    const QColor unavailableFg = ensureContrast(muted, normalBg, 4.5);

    QColor checkedFg = ensureContrast(accent, checkedBg, 4.5);
    if (contrastRatio(checkedFg, checkedHoverBg) < 4.5) {
        checkedFg = ensureContrast(checkedFg, checkedHoverBg, 4.5);
    }
    if (contrastRatio(checkedFg, checkedBg) < 4.5) {
        checkedFg = ensureContrast(checkedFg, checkedBg, 4.5);
    }

    panelBg_ = panelBg;
    borderColor_ = border;
    normalFg_ = normalFg;
    hoverBg_ = hoverBg;
    hoverFg_ = hoverFg;
    pressedBg_ = pressedBg;
    pressedFg_ = pressedFg;
    checkedBg_ = checkedBg;
    checkedHoverBg_ = checkedHoverBg;
    checkedFg_ = checkedFg;
    accentBorder_ = accentBorder;
    focusColor_ = focusColor;
    unavailableFg_ = unavailableFg;

    // 滑块由父控件 paintEvent 自绘（支持平滑滑动动画）；按钮本身绘制文字与焦点环，背景保持透明
    const QString style = QStringLiteral(R"QSS(
#ViewModeSwitcher {
    background: transparent;
    border: none;
}
#ViewModeSwitcher QToolButton {
    background: transparent;
    color: %normalFg%;
    border: 1px solid transparent;
    border-radius: 7px;
    padding: 2px 9px;
    font-size: 9pt;
    font-weight: normal;
}
#ViewModeSwitcher QToolButton:hover:!checked {
    color: %hoverFg%;
}
#ViewModeSwitcher QToolButton:pressed {
    color: %pressedFg%;
}
#ViewModeSwitcher QToolButton:checked {
    color: %checkedFg%;
    font-weight: bold;
}
#ViewModeSwitcher QToolButton:checked:hover {
    color: %checkedFg%;
}
#ViewModeSwitcher QToolButton:disabled {
    color: %unavailableFg%;
}
#ViewModeSwitcher QToolButton#ViewModeIrButton[unavailable="true"] {
    color: %unavailableFg%;
}
#ViewModeSwitcher QToolButton#ViewModeIrButton[unavailable="true"]:checked {
    color: %checkedFg%;
}
#ViewModeSwitcher QToolButton:focus {
    border: 2px solid %focus%;
    padding: 1px 8px;
}
#ViewModeSwitcher QToolButton:checked:focus {
    border: 2px solid %focus%;
    padding: 1px 8px;
}
)QSS");
    QString sheet = style;
    sheet.replace(QStringLiteral("%panelBg%"), hexColor(panelBg));
    sheet.replace(QStringLiteral("%border%"), hexColor(border));
    sheet.replace(QStringLiteral("%normalFg%"), hexColor(normalFg));
    sheet.replace(QStringLiteral("%hoverBg%"), hexColor(hoverBg));
    sheet.replace(QStringLiteral("%hoverFg%"), hexColor(hoverFg));
    sheet.replace(QStringLiteral("%pressedBg%"), hexColor(pressedBg));
    sheet.replace(QStringLiteral("%pressedFg%"), hexColor(pressedFg));
    sheet.replace(QStringLiteral("%checkedBg%"), hexColor(checkedBg));
    sheet.replace(QStringLiteral("%checkedHoverBg%"), hexColor(checkedHoverBg));
    sheet.replace(QStringLiteral("%checkedFg%"), hexColor(checkedFg));
    sheet.replace(QStringLiteral("%accentBorder%"), hexColor(accentBorder));
    sheet.replace(QStringLiteral("%focus%"), hexColor(focusColor));
    sheet.replace(QStringLiteral("%unavailableFg%"), hexColor(unavailableFg));

    QPalette pal = palette();
    pal.setColor(QPalette::Window, panelBg);
    pal.setColor(QPalette::WindowText, normalFg);
    pal.setColor(QPalette::Base, panelBg);
    pal.setColor(QPalette::Text, normalFg);
    pal.setColor(QPalette::Button, panelBg);
    pal.setColor(QPalette::ButtonText, normalFg);
    pal.setColor(QPalette::Highlight, checkedBg);
    pal.setColor(QPalette::HighlightedText, checkedFg);
    pal.setColor(QPalette::Mid, border);
    setPalette(pal);
    setStyleSheet(sheet);

    // 统一分段宽度，避免选中态加粗/焦点边框造成按钮抖动或文字裁切
    QFont boldFont = font();
    boldFont.setPointSize(9);
    boldFont.setBold(true);
    const QFontMetricsF metrics(boldFont);
    qreal widest = 0.0;
    for (QToolButton* button : buttons_) {
        widest = qMax(widest, metrics.horizontalAdvance(button->text()));
    }
    const int buttonWidth = qCeil(widest) + 22;
    for (QToolButton* button : buttons_) {
        button->setMinimumWidth(buttonWidth);
        // 暴露推导后的语义色，便于主题回归测试与外部一致性核对
        button->setProperty("normalBg", normalBg);
        button->setProperty("normalFg", normalFg);
        button->setProperty("hoverBg", hoverBg);
        button->setProperty("hoverFg", hoverFg);
        button->setProperty("checkedBg", checkedBg);
        button->setProperty("checkedFg", checkedFg);
        button->setProperty("focusColor", focusColor);
        button->setProperty("unavailableFg", unavailableFg);
        QPalette bp = button->palette();
        bp.setColor(QPalette::Button, panelBg);
        bp.setColor(QPalette::ButtonText, normalFg);
        bp.setColor(QPalette::Highlight, checkedBg);
        bp.setColor(QPalette::HighlightedText, checkedFg);
        bp.setColor(QPalette::WindowText, normalFg);
        button->setPalette(bp);
    }
    updateGeometry();
    if (!isIndicatorAnimating()) {
        applyIndicatorImmediately();
    }
    update();
}

bool ViewModeSwitcher::isIndicatorAnimating() const
{
    return indicatorAnim_ && indicatorAnim_->state() == QAbstractAnimation::Running;
}

QRectF ViewModeSwitcher::targetRectForButton(QToolButton* button) const
{
    if (!button) {
        return QRectF();
    }
    const QRect geometry(button->geometry());
    if (geometry.width() <= 0 || geometry.height() <= 0) {
        return QRectF();
    }
    return QRectF(geometry);
}

QRectF ViewModeSwitcher::targetRectForMode(DocumentTab::ViewMode mode) const
{
    return targetRectForButton(this->button(mode));
}

void ViewModeSwitcher::applyIndicatorImmediately()
{
    if (indicatorAnim_) {
        indicatorAnim_->stop();
    }
    const QRectF target = targetRectForMode(mode_);
    if (target.isValid() && !target.isEmpty()) {
        indicatorRect_ = target;
    }
    update();
}

void ViewModeSwitcher::animateIndicatorTo(const QRectF& target)
{
    if (!target.isValid() || target.isEmpty()) {
        return;
    }
    if (!indicatorAnim_ || !isVisible() || prefersReducedMotion()
        || indicatorRect_.isNull() || indicatorRect_.isEmpty()) {
        applyIndicatorImmediately();
        return;
    }
    const QRectF current = indicatorRect_;
    if (current == target) {
        indicatorAnim_->stop();
        indicatorRect_ = target;
        update();
        return;
    }
    indicatorAnim_->stop();
    // stop() 可能触发 finished 把 indicatorRect_ 设为旧终点，恢复为动画当前帧再反向/继续
    indicatorRect_ = current;
    animStartRect_ = current;
    animEndRect_ = target;
    indicatorAnim_->setStartValue(0.0);
    indicatorAnim_->setEndValue(1.0);
    indicatorAnim_->start();
}

void ViewModeSwitcher::updateIndicatorForMode(DocumentTab::ViewMode mode, bool animate)
{
    const QRectF target = targetRectForMode(mode);
    if (!target.isValid() || target.isEmpty()) {
        return;
    }
    if (isIndicatorAnimating() && animEndRect_ == target) {
        return;
    }
    if (!animate || !isVisible() || prefersReducedMotion()) {
        applyIndicatorImmediately();
        return;
    }
    animateIndicatorTo(target);
}

void ViewModeSwitcher::clearHover()
{
    if (hoveredIndex_ != -1) {
        hoveredIndex_ = -1;
        update();
    }
}

void ViewModeSwitcher::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(borderColor_, 1.0));
    painter.setBrush(panelBg_);
    painter.drawRoundedRect(track, 9.0, 9.0);

    if (!isIndicatorAnimating()) {
        const QRectF target = targetRectForMode(mode_);
        if (target.isValid() && !target.isEmpty()) {
            indicatorRect_ = target;
        }
    }

    // 非选中分段的悬停反馈（自绘，避免 QSS 悬停残留；移开即清除）
    if (hoveredIndex_ >= 0 && hoveredIndex_ < buttons_.size()) {
        QToolButton* hovered = buttons_.at(hoveredIndex_);
        if (hovered && hovered != button(mode_)) {
            const QRectF hoverRect = targetRectForButton(hovered);
            if (hoverRect.isValid() && !hoverRect.isEmpty()) {
                QColor hoverFill = hoverBg_;
                hoverFill.setAlpha(theme_.dark ? 140 : 180);
                painter.setPen(Qt::NoPen);
                painter.setBrush(hoverFill);
                painter.drawRoundedRect(hoverRect.adjusted(1.0, 1.0, -1.0, -1.0), 7.0, 7.0);
            }
        }
    }

    // 选中滑块（带轻微投影与强调色描边）
    if (indicatorRect_.isValid() && !indicatorRect_.isEmpty()) {
        const QRectF pill = indicatorRect_.adjusted(0.5, 0.5, -0.5, -0.5);
        const bool selectedHovered = hoveredIndex_ >= 0 && hoveredIndex_ < buttons_.size()
            && buttons_.at(hoveredIndex_) == button(mode_);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, theme_.dark ? 46 : 20));
        painter.drawRoundedRect(pill.translated(0.0, 1.0), 7.0, 7.0);
        painter.setPen(QPen(accentBorder_, 1.0));
        painter.setBrush(selectedHovered ? checkedHoverBg_ : checkedBg_);
        painter.drawRoundedRect(pill, 7.0, 7.0);
    }
}

void ViewModeSwitcher::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (QLayout* l = layout()) {
        l->activate();
    }
    if (isIndicatorAnimating()) {
        const QRectF current = indicatorRect_;
        indicatorAnim_->stop();
        indicatorRect_ = current;
    }
    applyIndicatorImmediately();
}

void ViewModeSwitcher::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (QLayout* l = layout()) {
        l->activate();
    }
    applyIndicatorImmediately();
}

void ViewModeSwitcher::hideEvent(QHideEvent* event)
{
    clearHover();
    if (indicatorAnim_) {
        indicatorAnim_->stop();
    }
    QWidget::hideEvent(event);
}

void ViewModeSwitcher::leaveEvent(QEvent* event)
{
    clearHover();
    QWidget::leaveEvent(event);
}

bool ViewModeSwitcher::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
        QToolButton* button = qobject_cast<QToolButton*>(watched);
        if (button && buttons_.contains(button)) {
            const int index = buttons_.indexOf(button);
            if (event->type() == QEvent::Enter) {
                if (hoveredIndex_ != index) {
                    hoveredIndex_ = index;
                    update();
                }
            } else if (hoveredIndex_ == index) {
                hoveredIndex_ = -1;
                update();
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    if (event->type() == QEvent::KeyPress) {
        QToolButton* button = qobject_cast<QToolButton*>(watched);
        if (button && buttons_.contains(button)) {
            QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
            switch (keyEvent->key()) {
            case Qt::Key_Space:
            case Qt::Key_Select:
            case Qt::Key_Return:
            case Qt::Key_Enter:
                if (button->isEnabled()) {
                    button->click();
                }
                return true;
            case Qt::Key_Left:
            case Qt::Key_Right: {
                const int index = buttons_.indexOf(button);
                const int count = buttons_.size();
                if (count > 0 && index >= 0) {
                    const int delta = keyEvent->key() == Qt::Key_Left ? -1 : 1;
                    const int next = (index + delta + count) % count;
                    buttons_.at(next)->setFocus(Qt::OtherFocusReason);
                }
                return true;
            }
            case Qt::Key_Home:
                if (!buttons_.isEmpty()) {
                    buttons_.first()->setFocus(Qt::OtherFocusReason);
                }
                return true;
            case Qt::Key_End:
                if (!buttons_.isEmpty()) {
                    buttons_.last()->setFocus(Qt::OtherFocusReason);
                }
                return true;
            default:
                break;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace qingmo
