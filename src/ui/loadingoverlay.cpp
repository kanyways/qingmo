// QingMo - 可复用加载遮罩实现（纯 QPainter 自绘，无子控件）
#include "ui/loadingoverlay.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QContextMenuEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QShowEvent>
#include <QHideEvent>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <cmath>

namespace qingmo {

namespace {

constexpr int kSpinnerIntervalMs = 16;
constexpr qreal kSpinnerStepDeg = 6.0;
constexpr int kCardRadius = 14;
constexpr int kSpinnerSize = 36;

QColor fallbackColor(const QColor& color, const QColor& fallback)
{
    return color.isValid() ? color : fallback;
}

QColor blendColors(const QColor& a, const QColor& b, qreal t)
{
    const qreal k = qBound(0.0, t, 1.0);
    const QColor ca = a.toRgb();
    const QColor cb = b.toRgb();
    return QColor(qRound(ca.red() * (1.0 - k) + cb.red() * k),
                  qRound(ca.green() * (1.0 - k) + cb.green() * k),
                  qRound(ca.blue() * (1.0 - k) + cb.blue() * k));
}

} // namespace

LoadingOverlay::LoadingOverlay(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("LoadingOverlay"));
    setAttribute(Qt::WA_NoMousePropagation, true);
    setFocusPolicy(Qt::StrongFocus);
    setVisible(false);
    reduceMotion_ = reduceMotionEnabled();
    theme_ = makeTheme(ThemeKind::Light);
    themeSet_ = true;

    spinnerTimer_.setInterval(kSpinnerIntervalMs);
    connect(&spinnerTimer_, &QTimer::timeout, this, [this]() {
        angleDeg_ = std::fmod(angleDeg_ + kSpinnerStepDeg, 360.0);
        update();
    });
    if (parent) {
        parent->installEventFilter(this);
        syncGeometry();
    }
}

LoadingOverlay::~LoadingOverlay()
{
    stopSpinner();
    if (fadeAnimation_) {
        fadeAnimation_->stop();
    }
    if (parentWidget()) {
        parentWidget()->removeEventFilter(this);
    }
}

bool LoadingOverlay::reduceMotionEnabled()
{
    const QString value = qEnvironmentVariable("QINGMO_REDUCE_MOTION").trimmed();
    if (value.isEmpty() || value == QStringLiteral("0")) {
        return false;
    }
    return value.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0;
}

void LoadingOverlay::setTheme(const Theme& theme)
{
    theme_ = theme;
    themeSet_ = true;
    updateAccessibleText();
    update();
}

void LoadingOverlay::setFocusOnShow(bool enabled)
{
    focusOnShow_ = enabled;
    setFocusPolicy(enabled ? Qt::StrongFocus : Qt::NoFocus);
}

void LoadingOverlay::setMinimumVisibleMs(int ms)
{
    minimumVisibleMs_ = qMax(0, ms);
}

void LoadingOverlay::showIndeterminate(const QString& title, const QString& detail)
{
    progressMode_ = false;
    percent_ = 0;
    title_ = title;
    detail_ = detail;
    angleDeg_ = 0.0;
    showInternal();
}

void LoadingOverlay::showProgress(const QString& title, int percent, const QString& detail)
{
    progressMode_ = true;
    percent_ = qBound(0, percent, 100);
    title_ = title;
    detail_ = detail;
    showInternal();
}

void LoadingOverlay::showInternal()
{
    if (fadeAnimation_ && fadeAnimation_->state() == QAbstractAnimation::Running) {
        fadeAnimation_->stop();
    }
    fading_ = false;
    opacity_ = 1.0;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    const bool wasActive = active_;
    active_ = true;
    if (!wasActive && focusOnShow_) {
        QWidget* fw = QApplication::focusWidget();
        previousFocus_ = (fw && fw != this) ? fw : nullptr;
    }
    syncGeometry();
    updateAccessibleText();
    show();
    raise();
    update();
    if (focusOnShow_) {
        setFocus(Qt::OtherFocusReason);
    }
    if (isVisible()) {
        startSpinner();
    }
    if (!wasActive) {
        emit visibilityChanged(true);
    }
}

void LoadingOverlay::hide()
{
    hideNow();
}

void LoadingOverlay::hideNow()
{
    const bool wasActive = active_;
    if (fadeAnimation_ && fadeAnimation_->state() == QAbstractAnimation::Running) {
        fadeAnimation_->stop();
    }
    fading_ = false;
    opacity_ = 1.0;
    stopSpinner();
    active_ = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    const bool hadFocus = QApplication::focusWidget() == this;
    if (isVisible()) {
        QWidget::hide();
    }
    if (focusOnShow_ && hadFocus && previousFocus_ && previousFocus_ != this
        && previousFocus_->isVisible()) {
        previousFocus_->setFocus(Qt::OtherFocusReason);
    }
    previousFocus_.clear();
    if (wasActive) {
        emit visibilityChanged(false);
    }
}

void LoadingOverlay::hideAnimated(int durationMs)
{
    if (!active_ && !isVisible()) {
        hideNow();
        return;
    }
    if (reduceMotion_ || durationMs <= 0 || !isVisible()) {
        hideNow();
        return;
    }
    if (fading_) {
        return;
    }
    fading_ = true;
    stopSpinner();
    // 淡出期间不再拦截输入，并尽早把键盘焦点还给原控件
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    if (focusOnShow_ && QApplication::focusWidget() == this && previousFocus_ && previousFocus_ != this
        && previousFocus_->isVisible()) {
        previousFocus_->setFocus(Qt::OtherFocusReason);
        previousFocus_.clear();
    }
    if (!fadeAnimation_) {
        fadeAnimation_ = new QVariantAnimation(this);
        connect(fadeAnimation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            opacity_ = value.toReal();
            update();
        });
        connect(fadeAnimation_, &QVariantAnimation::finished, this, [this]() {
            if (fading_) {
                hideNow();
            }
        });
    }
    fadeAnimation_->stop();
    fadeAnimation_->setStartValue(1.0);
    fadeAnimation_->setEndValue(0.0);
    fadeAnimation_->setDuration(durationMs);
    fadeAnimation_->setEasingCurve(QEasingCurve::OutCubic);
    fadeAnimation_->start();
}

void LoadingOverlay::startSpinner()
{
    if (reduceMotion_) {
        return;
    }
    if (!spinnerTimer_.isActive()) {
        spinnerTimer_.start();
    }
}

void LoadingOverlay::stopSpinner()
{
    spinnerTimer_.stop();
}

void LoadingOverlay::syncGeometry()
{
    if (QWidget* parent = parentWidget()) {
        if (geometry() != parent->rect()) {
            setGeometry(parent->rect());
        }
    }
}

void LoadingOverlay::updateAccessibleText()
{
    const QString name = title_.isEmpty() ? QStringLiteral("正在加载") : title_;
    setAccessibleName(name);
    QString desc = detail_;
    if (progressMode_) {
        const QString pct = QStringLiteral("进度 %1%").arg(percent_);
        desc = desc.isEmpty() ? pct : desc + QStringLiteral("，") + pct;
    }
    setAccessibleDescription(desc);
    QString tip = title_;
    if (!detail_.isEmpty()) {
        tip += QLatin1Char('\n') + detail_;
    }
    if (progressMode_) {
        tip += QStringLiteral("\n进度 %1%").arg(percent_);
    }
    setToolTip(tip);
}

bool LoadingOverlay::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == parentWidget()) {
        if (event->type() == QEvent::Resize) {
            syncGeometry();
        } else if (event->type() == QEvent::Show && active_) {
            syncGeometry();
            raise();
            if (!reduceMotion_) {
                startSpinner();
            }
        } else if (event->type() == QEvent::Hide) {
            stopSpinner();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LoadingOverlay::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    syncGeometry();
    raise();
    if (active_ && !reduceMotion_) {
        startSpinner();
    }
}

void LoadingOverlay::hideEvent(QHideEvent* event)
{
    stopSpinner();
    QWidget::hideEvent(event);
}

void LoadingOverlay::mousePressEvent(QMouseEvent* event)
{
    event->accept();
}

void LoadingOverlay::mouseReleaseEvent(QMouseEvent* event)
{
    event->accept();
}

void LoadingOverlay::mouseMoveEvent(QMouseEvent* event)
{
    event->accept();
}

void LoadingOverlay::mouseDoubleClickEvent(QMouseEvent* event)
{
    event->accept();
}

void LoadingOverlay::wheelEvent(QWheelEvent* event)
{
    event->accept();
}

void LoadingOverlay::contextMenuEvent(QContextMenuEvent* event)
{
    event->accept();
}

void LoadingOverlay::keyPressEvent(QKeyEvent* event)
{
    event->accept();
}

void LoadingOverlay::keyReleaseEvent(QKeyEvent* event)
{
    event->accept();
}

bool LoadingOverlay::focusNextPrevChild(bool)
{
    return false;
}

void LoadingOverlay::drawSpinner(QPainter& painter, const QRectF& rect, const QColor& trackColor,
                                 const QColor& arcColor) const
{
    const qreal penWidth = 3.2;
    const QRectF inner = rect.adjusted(penWidth / 2.0, penWidth / 2.0, -penWidth / 2.0, -penWidth / 2.0);
    painter.setPen(QPen(trackColor, penWidth, Qt::SolidLine, Qt::RoundCap));
    painter.setBrush(Qt::NoBrush);
    painter.drawArc(inner, 0, 360 * 16);
    painter.setPen(QPen(arcColor, penWidth, Qt::SolidLine, Qt::RoundCap));
    const int startAngle = static_cast<int>((90.0 - angleDeg_) * 16.0);
    painter.drawArc(inner, startAngle, -100 * 16);
}

void LoadingOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setOpacity(qBound(0.0, opacity_, 1.0));

    const bool dark = theme_.dark;
    const QColor windowBg = fallbackColor(theme_.windowBg, dark ? QColor(31, 33, 37) : QColor(246, 247, 249));
    const QColor cardBg = fallbackColor(theme_.panelBg, dark ? QColor(42, 44, 49) : QColor(255, 255, 255));
    const QColor borderColor = fallbackColor(theme_.border, dark ? QColor(58, 61, 68) : QColor(216, 220, 226));
    const QColor accentRaw = fallbackColor(theme_.accent, dark ? QColor(122, 162, 255) : QColor(47, 111, 237));
    const QColor textRaw = fallbackColor(theme_.text, dark ? QColor(236, 237, 239) : QColor(31, 35, 40));
    const QColor mutedRaw = fallbackColor(theme_.muted, dark ? QColor(168, 173, 183) : QColor(91, 100, 114));

    QColor scrim = windowBg;
    scrim.setAlpha(dark ? 200 : 210);
    painter.fillRect(rect(), scrim);

    const QColor textColor = ensureContrast(textRaw, cardBg, 4.5);
    const QColor mutedColor = ensureContrast(mutedRaw, cardBg, 4.5);
    const QColor arcColor = ensureContrast(accentRaw, cardBg, 3.0);
    const QColor percentColor = ensureContrast(accentRaw, cardBg, 4.5);
    const QColor spinnerTrack = blendColors(borderColor, cardBg, 0.25);
    const QColor barTrack = blendColors(borderColor, cardBg, 0.15);

    QFont baseFont = font();
    if (baseFont.pointSizeF() <= 0.0) {
        baseFont.setPointSizeF(10.0);
    }
    QFont titleFont = baseFont;
    titleFont.setPointSizeF(qMax(11.0, baseFont.pointSizeF() + 2.5));
    titleFont.setWeight(QFont::DemiBold);
    QFont detailFont = baseFont;
    detailFont.setPointSizeF(qMax(9.0, baseFont.pointSizeF() - 0.5));
    QFont percentFont = detailFont;
    percentFont.setWeight(QFont::DemiBold);
    const QFontMetrics titleMetrics(titleFont);
    const QFontMetrics detailMetrics(detailFont);
    const QFontMetrics percentMetrics(percentFont);

    const int margin = width() < 260 ? 12 : 24;
    int cardW = qMin(380, width() - margin * 2);
    if (cardW < 140) {
        cardW = qMax(80, width() - 8);
    }
    const int hPad = cardW < 260 ? 16 : 24;
    const int contentW = qMax(40, cardW - hPad * 2);
    const int titleLineH = titleMetrics.height();
    const int detailLineH = detailMetrics.height();
    const int percentLineH = percentMetrics.height();

    // 先计算内容高度，再确定卡片位置
    int y = 24;
    const int spinnerTop = y;
    y += kSpinnerSize;
    y += 14;
    const int titleTop = y;
    y += titleLineH;
    int detailTop = -1;
    if (!detail_.isEmpty()) {
        y += 6;
        detailTop = y;
        y += detailLineH;
    }
    int percentTop = -1;
    int barTop = -1;
    if (progressMode_) {
        y += 16;
        percentTop = y;
        y += percentLineH;
        y += 8;
        barTop = y;
        y += 6;
    }
    y += 24;
    const int cardH = y;
    const QRectF card((width() - cardW) / 2.0, (height() - cardH) / 2.0, cardW, cardH);

    // 柔和投影：低透明度圆角矩形层叠
    painter.setPen(Qt::NoPen);
    for (int i = 3; i >= 1; --i) {
        const qreal grow = i * 1.8;
        const QRectF shadowRect = card.adjusted(-grow, -grow + 2.0, grow, grow + 3.0);
        QColor shadow(0, 0, 0, (dark ? 12 : 7) * (4 - i));
        painter.setBrush(shadow);
        painter.drawRoundedRect(shadowRect, kCardRadius + grow, kCardRadius + grow);
    }
    painter.setBrush(cardBg);
    painter.setPen(QPen(borderColor, 1.0));
    painter.drawRoundedRect(card, kCardRadius, kCardRadius);

    // spinner
    const QRectF spinnerRect(card.center().x() - kSpinnerSize / 2.0, card.top() + spinnerTop,
                             kSpinnerSize, kSpinnerSize);
    drawSpinner(painter, spinnerRect, spinnerTrack, arcColor);

    // 标题
    painter.setFont(titleFont);
    painter.setPen(textColor);
    const QString titleText = titleMetrics.elidedText(title_, Qt::ElideRight, contentW);
    painter.drawText(QRectF(card.left() + hPad, card.top() + titleTop, contentW, titleLineH),
                     Qt::AlignHCenter | Qt::AlignVCenter, titleText);

    // 说明
    if (detailTop >= 0) {
        painter.setFont(detailFont);
        painter.setPen(mutedColor);
        const QString detailText = detailMetrics.elidedText(detail_, Qt::ElideRight, contentW);
        painter.drawText(QRectF(card.left() + hPad, card.top() + detailTop, contentW, detailLineH),
                         Qt::AlignHCenter | Qt::AlignVCenter, detailText);
    }

    if (progressMode_) {
        painter.setFont(percentFont);
        painter.setPen(percentColor);
        const QString pctText = QStringLiteral("%1%").arg(percent_);
        painter.drawText(QRectF(card.left() + hPad, card.top() + percentTop, contentW, percentLineH),
                         Qt::AlignRight | Qt::AlignVCenter, pctText);

        const QRectF barRect(card.left() + hPad, card.top() + barTop, contentW, 6.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(barTrack);
        painter.drawRoundedRect(barRect, 3.0, 3.0);
        if (percent_ > 0) {
            const qreal fillW = qMax<qreal>(6.0, contentW * percent_ / 100.0);
            const QRectF fillRect(barRect.left(), barRect.top(), qMin<qreal>(fillW, contentW), barRect.height());
            painter.setBrush(arcColor);
            painter.drawRoundedRect(fillRect, 3.0, 3.0);
        }
    }
}

} // namespace qingmo
