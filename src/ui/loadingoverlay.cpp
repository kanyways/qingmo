// QingMo - 可复用加载遮罩实现（纯 QPainter 自绘，无子控件、无阴影特效）
#include "ui/loadingoverlay.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QContextMenuEvent>
#include <QEasingCurve>
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QShowEvent>
#include <QHideEvent>
#include <QStringList>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <cmath>

namespace qingmo {

namespace {

constexpr int kFrameIntervalMs = 16;
constexpr int kIndeterminateCardMs = 1200;
constexpr int kIndeterminatePillMs = 1000;
constexpr int kCheckDrawMs = 220;
constexpr int kCompleteHoldMs = 200;
constexpr int kReduceHoldMs = 120;
constexpr int kFadeCardMs = 160;
constexpr int kFadePillMs = 120;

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

QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(qBound(0, alpha, 255));
    return color;
}

QColor compositeOver(const QColor& fg, const QColor& bg)
{
    const QColor f = fg.toRgb();
    const QColor b = bg.toRgb();
    const qreal a = f.alphaF();
    if (a >= 0.999) {
        return f;
    }
    return QColor(qRound(f.red() * a + b.red() * (1.0 - a)),
                  qRound(f.green() * a + b.green() * (1.0 - a)),
                  qRound(f.blue() * a + b.blue() * (1.0 - a)));
}

qreal easeInOutCubic(qreal t)
{
    const qreal x = qBound(0.0, t, 1.0);
    if (x < 0.5) {
        return 4.0 * x * x * x;
    }
    const qreal f = -2.0 * x + 2.0;
    return 1.0 - std::pow(f, 3.0) / 2.0;
}

QString baseNameFromPath(const QString& name)
{
    const int slash = qMax(name.lastIndexOf(QLatin1Char('/')), name.lastIndexOf(QLatin1Char('\\')));
    return slash >= 0 ? name.mid(slash + 1) : name;
}

QString extensionFromName(const QString& name)
{
    const QString base = baseNameFromPath(name);
    const int dot = base.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot >= base.size() - 1) {
        return QString();
    }
    return base.mid(dot + 1).toUpper();
}

QString stageLabel(int index, int total)
{
    static const char* const kNames[4] = {"排队", "读取", "解析", "准备"};
    if (index < 0 || total <= 0) {
        return QString();
    }
    if (total >= 2 && total <= 4) {
        const int pos = (4 - total) + index;
        if (pos >= 0 && pos < 4) {
            return QString::fromUtf8(kNames[pos]);
        }
    } else if (total == 1 && index == 0) {
        return QString::fromUtf8(kNames[1]);
    }
    return QStringLiteral("步骤 %1").arg(index + 1);
}

// 中间省略文件名并尽量保留扩展名（尾缀最多 10 字符）；极窄时退化为右侧省略
QString elideMiddleKeepExtension(const QFontMetrics& fm, const QString& text, int maxWidth)
{
    if (text.isEmpty() || maxWidth <= 0) {
        return QString();
    }
    if (fm.horizontalAdvance(text) <= maxWidth) {
        return text;
    }
    const int dot = text.lastIndexOf(QLatin1Char('.'));
    if (dot > 0 && dot < text.size() - 1) {
        const QString suffix = text.mid(dot);
        const QString kept = suffix.size() <= 10 ? suffix : suffix.right(10);
        const qreal suffixW = fm.horizontalAdvance(kept);
        const qreal prefixW = maxWidth - suffixW;
        const qreal ellipsisW = fm.horizontalAdvance(QStringLiteral("…"));
        if (!kept.isEmpty() && prefixW > ellipsisW + 4.0) {
            const QString prefix = text.left(text.size() - kept.size());
            const QString elidedPrefix = fm.elidedText(prefix, Qt::ElideRight, qRound(prefixW));
            if (!elidedPrefix.isEmpty()) {
                return elidedPrefix + kept;
            }
        }
    }
    return fm.elidedText(text, Qt::ElideRight, maxWidth);
}

QFont makeUiFont(const QFont& base, int pixelSize, QFont::Weight weight)
{
    QFont f = base;
    f.setPixelSize(qMax(8, pixelSize));
    f.setWeight(weight);
    return f;
}

struct Palette {
    bool dark = false;
    QColor windowBg;
    QColor panelBg;
    QColor border;
    QColor text;
    QColor muted;
    QColor accent;
};

Palette resolvePalette(const Theme& theme)
{
    Palette p;
    p.dark = theme.dark;
    p.windowBg = fallbackColor(theme.windowBg, p.dark ? QColor(31, 33, 37) : QColor(246, 247, 249));
    p.panelBg = fallbackColor(theme.panelBg, p.dark ? QColor(42, 44, 49) : QColor(255, 255, 255));
    p.border = fallbackColor(theme.border, p.dark ? QColor(58, 61, 68) : QColor(216, 220, 226));
    p.text = fallbackColor(theme.text, p.dark ? QColor(236, 237, 239) : QColor(31, 35, 40));
    p.muted = fallbackColor(theme.muted, p.dark ? QColor(168, 173, 183) : QColor(91, 100, 114));
    p.accent = fallbackColor(theme.accent, p.dark ? QColor(122, 162, 255) : QColor(47, 111, 237));
    return p;
}

void drawCheckMark(QPainter& painter, const QPointF& center, qreal size, const QColor& color,
                   qreal progress, qreal penWidth)
{
    const qreal pr = qBound(0.0, progress, 1.0);
    if (pr <= 0.0) {
        return;
    }
    const QPointF p0(center.x() - 0.42 * size, center.y() + 0.02 * size);
    const QPointF p1(center.x() - 0.10 * size, center.y() + 0.34 * size);
    const QPointF p2(center.x() + 0.48 * size, center.y() - 0.34 * size);
    const qreal l1 = QLineF(p0, p1).length();
    const qreal l2 = QLineF(p1, p2).length();
    const qreal total = l1 + l2;
    if (total <= 0.0) {
        return;
    }
    const qreal drawn = total * pr;
    QPainterPath path;
    path.moveTo(p0);
    if (drawn <= l1) {
        const qreal f = l1 > 0.0 ? drawn / l1 : 1.0;
        path.lineTo(p0 + (p1 - p0) * f);
    } else {
        path.lineTo(p1);
        const qreal f = l2 > 0.0 ? (drawn - l1) / l2 : 1.0;
        path.lineTo(p1 + (p2 - p1) * f);
    }
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(color, penWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);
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

    // 16ms 帧定时器只负责触发重绘，动画相位在 paintEvent 中按 QElapsedTimer 计算
    frameTimer_.setInterval(kFrameIntervalMs);
    connect(&frameTimer_, &QTimer::timeout, this, [this]() {
        update();
    });
    completionHoldTimer_.setSingleShot(true);
    connect(&completionHoldTimer_, &QTimer::timeout, this, [this]() {
        if (active_ && completed_) {
            hideAnimated(presentation_ == Presentation::PreviewPill ? kFadePillMs : kFadeCardMs);
        }
    });
    if (parent) {
        parent->installEventFilter(this);
        syncGeometry();
    }
}

LoadingOverlay::~LoadingOverlay()
{
    stopFrameTimer();
    completionHoldTimer_.stop();
    if (progressAnimation_) {
        progressAnimation_->stop();
    }
    if (checkAnimation_) {
        checkAnimation_->stop();
    }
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

void LoadingOverlay::setPresentation(Presentation presentation)
{
    if (presentation_ == presentation) {
        return;
    }
    presentation_ = presentation;
    const bool pill = presentation_ == Presentation::PreviewPill;
    if (pill) {
        if (hasFocus()) {
            const bool hadPrevious = previousFocus_ && previousFocus_ != this && previousFocus_->isVisible();
            clearFocus();
            if (hadPrevious) {
                previousFocus_->setFocus(Qt::OtherFocusReason);
            }
            previousFocus_.clear();
        }
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    } else {
        setFocusPolicy(focusOnShow_ ? Qt::StrongFocus : Qt::NoFocus);
        setAttribute(Qt::WA_TransparentForMouseEvents, false);
    }
    updateAccessibleText();
    update();
}

void LoadingOverlay::setFocusOnShow(bool enabled)
{
    focusOnShow_ = enabled;
    setFocusPolicy(presentation_ == Presentation::PreviewPill
                       ? Qt::NoFocus
                       : (enabled ? Qt::StrongFocus : Qt::NoFocus));
}

void LoadingOverlay::setMinimumVisibleMs(int ms)
{
    minimumVisibleMs_ = qMax(0, ms);
}

void LoadingOverlay::setFileInfo(const QString& fileName, const QString& extension)
{
    fileName_ = fileName;
    QString ext = extension.trimmed();
    while (ext.startsWith(QLatin1Char('.'))) {
        ext.remove(0, 1);
    }
    extension_ = ext.toUpper();
    updateAccessibleText();
    update();
}

QString LoadingOverlay::fileExtension() const
{
    if (!extension_.isEmpty()) {
        return extension_;
    }
    return extensionFromName(fileName_);
}

void LoadingOverlay::setQueueInfo(int current, int total)
{
    queueTotal_ = qMax(0, total);
    queueCurrent_ = queueTotal_ > 0 ? qBound(0, current, queueTotal_) : 0;
    updateAccessibleText();
    update();
}

void LoadingOverlay::setStage(int index, int total, const QString& detail)
{
    stageTotal_ = qMax(0, total);
    if (stageTotal_ <= 0 || index < 0) {
        stageIndex_ = -1;
    } else {
        stageIndex_ = qBound(0, index, stageTotal_ - 1);
    }
    stageDetail_ = detail;
    updateAccessibleText();
    update();
}

void LoadingOverlay::setCompleted(bool completed)
{
    if (completed_ == completed) {
        return;
    }
    if (!completed) {
        cancelCompletionSequence();
        completed_ = false;
        updateAccessibleText();
        update();
        return;
    }
    cancelCompletionSequence();
    if (progressAnimation_ && progressAnimation_->state() == QAbstractAnimation::Running) {
        progressAnimation_->stop();
    }
    completed_ = true;
    progressMode_ = true;
    percent_ = 100;
    displayedPercent_ = 100.0;
    stopFrameTimer();

    if (!active_ || !isVisible()) {
        checkProgress_ = 1.0;
        updateAccessibleText();
        update();
        return;
    }
    if (reduceMotion_) {
        checkProgress_ = 1.0;
        updateAccessibleText();
        update();
        completionHoldTimer_.start(kReduceHoldMs);
        return;
    }
    if (!checkAnimation_) {
        checkAnimation_ = new QVariantAnimation(this);
        connect(checkAnimation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            checkProgress_ = qBound(0.0, value.toReal(), 1.0);
            update();
        });
        connect(checkAnimation_, &QVariantAnimation::finished, this, [this]() {
            if (completed_ && active_) {
                completionHoldTimer_.start(kCompleteHoldMs);
            }
        });
    }
    checkAnimation_->stop();
    checkAnimation_->setStartValue(0.0);
    checkAnimation_->setEndValue(1.0);
    checkAnimation_->setDuration(kCheckDrawMs);
    checkAnimation_->setEasingCurve(QEasingCurve::OutCubic);
    checkAnimation_->start();
    updateAccessibleText();
    update();
}

void LoadingOverlay::showCompleted(const QString& title, const QString& detail)
{
    if (!title.isEmpty()) {
        title_ = title;
    } else {
        title_ = presentation_ == Presentation::PreviewPill ? QStringLiteral("预览已就绪")
                                                             : QStringLiteral("已就绪");
    }
    if (!detail.isEmpty()) {
        detail_ = detail;
    }
    cancelCompletionSequence();
    if (progressAnimation_ && progressAnimation_->state() == QAbstractAnimation::Running) {
        progressAnimation_->stop();
    }
    completed_ = false;
    progressMode_ = true;
    percent_ = 100;
    displayedPercent_ = 100.0;
    showInternal();
    setCompleted(true);
}

void LoadingOverlay::showIndeterminate(const QString& title, const QString& detail)
{
    cancelCompletionSequence();
    if (progressAnimation_ && progressAnimation_->state() == QAbstractAnimation::Running) {
        progressAnimation_->stop();
    }
    completed_ = false;
    progressMode_ = false;
    percent_ = 0;
    displayedPercent_ = 0.0;
    title_ = title;
    detail_ = detail;
    showInternal();
}

void LoadingOverlay::showProgress(const QString& title, int percent, const QString& detail)
{
    cancelCompletionSequence();
    if (progressAnimation_ && progressAnimation_->state() == QAbstractAnimation::Running) {
        progressAnimation_->stop();
    }
    completed_ = false;
    progressMode_ = true;
    title_ = title;
    detail_ = detail;
    const int target = qBound(0, percent, 100);
    percent_ = target;
    showInternal();
    if (!reduceMotion_ && static_cast<qreal>(target) > displayedPercent_) {
        startProgressAnimation(target, target >= 100 ? 200 : 180);
    } else {
        displayedPercent_ = static_cast<qreal>(target);
        update();
    }
}

void LoadingOverlay::startProgressAnimation(int target, int durationMs)
{
    if (!progressAnimation_) {
        progressAnimation_ = new QVariantAnimation(this);
        connect(progressAnimation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            displayedPercent_ = qBound(0.0, value.toReal(), static_cast<qreal>(percent_));
            update();
        });
        connect(progressAnimation_, &QVariantAnimation::finished, this, [this]() {
            displayedPercent_ = static_cast<qreal>(percent_);
            update();
        });
    }
    progressAnimation_->stop();
    progressAnimation_->setStartValue(displayedPercent_);
    progressAnimation_->setEndValue(static_cast<qreal>(target));
    progressAnimation_->setDuration(qMax(1, durationMs));
    progressAnimation_->setEasingCurve(QEasingCurve::OutCubic);
    progressAnimation_->start();
}

void LoadingOverlay::cancelCompletionSequence()
{
    completionHoldTimer_.stop();
    if (checkAnimation_ && checkAnimation_->state() == QAbstractAnimation::Running) {
        checkAnimation_->stop();
    }
    checkProgress_ = 0.0;
}

void LoadingOverlay::showInternal()
{
    if (fadeAnimation_ && fadeAnimation_->state() == QAbstractAnimation::Running) {
        fadeAnimation_->stop();
    }
    fading_ = false;
    opacity_ = 1.0;
    const bool pill = presentation_ == Presentation::PreviewPill;
    setAttribute(Qt::WA_TransparentForMouseEvents, pill);
    const bool wasActive = active_;
    active_ = true;
    if (!wasActive && focusOnShow_ && !pill) {
        QWidget* fw = QApplication::focusWidget();
        previousFocus_ = (fw && fw != this) ? fw : nullptr;
    }
    syncGeometry();
    updateAccessibleText();
    show();
    raise();
    update();
    if (!wasActive && focusOnShow_ && !pill) {
        setFocus(Qt::OtherFocusReason);
    }
    motionClock_.start();
    if (!reduceMotion_) {
        startFrameTimer();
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
    completionHoldTimer_.stop();
    if (progressAnimation_ && progressAnimation_->state() == QAbstractAnimation::Running) {
        progressAnimation_->stop();
    }
    if (checkAnimation_ && checkAnimation_->state() == QAbstractAnimation::Running) {
        checkAnimation_->stop();
    }
    fading_ = false;
    opacity_ = 1.0;
    completed_ = false;
    checkProgress_ = 0.0;
    displayedPercent_ = 0.0;
    stopFrameTimer();
    active_ = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, presentation_ == Presentation::PreviewPill);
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
    stopFrameTimer();
    completionHoldTimer_.stop();
    if (progressAnimation_ && progressAnimation_->state() == QAbstractAnimation::Running) {
        progressAnimation_->stop();
    }
    if (checkAnimation_ && checkAnimation_->state() == QAbstractAnimation::Running) {
        checkAnimation_->stop();
    }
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

void LoadingOverlay::startFrameTimer()
{
    if (reduceMotion_ || completed_ || fading_ || !active_ || !isVisible()) {
        return;
    }
    if (!frameTimer_.isActive()) {
        frameTimer_.start();
    }
}

void LoadingOverlay::stopFrameTimer()
{
    frameTimer_.stop();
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
    const bool pill = presentation_ == Presentation::PreviewPill;
    const int bucket = completed_ ? 10 : qBound(0, percent_ / 10, 10);
    QStringList keyParts;
    keyParts << QString::number(static_cast<int>(presentation_))
             << title_
             << detail_
             << fileName_
             << fileExtension()
             << QString::number(queueCurrent_)
             << QString::number(queueTotal_)
             << QString::number(stageIndex_)
             << QString::number(stageTotal_)
             << stageDetail_
             << (progressMode_ ? QStringLiteral("1") : QStringLiteral("0"))
             << (completed_ ? QStringLiteral("1") : QStringLiteral("0"))
             << QString::number(bucket);
    const QString key = keyParts.join(QLatin1Char('|'));
    if (key == lastAccessibleKey_) {
        return;
    }
    lastAccessibleKey_ = key;

    const QString fileDisplay = baseNameFromPath(fileName_);
    const bool showQueue = queueTotal_ >= 2 && queueCurrent_ >= 1 && queueCurrent_ <= queueTotal_;
    const QString stageText = !stageDetail_.isEmpty()
        ? stageDetail_
        : ((stageIndex_ >= 0 && stageTotal_ > 0) ? stageLabel(stageIndex_, stageTotal_) : QString());

    QString name;
    QString desc;
    QStringList tipLines;
    if (pill) {
        if (completed_) {
            name = QStringLiteral("预览已就绪");
        } else if (progressMode_) {
            name = QStringLiteral("预览正在渲染 %1%").arg(percent_);
        } else {
            name = title_.isEmpty() ? QStringLiteral("预览正在准备") : title_;
        }
        QStringList descParts;
        if (!stageText.isEmpty()) {
            descParts << stageText;
        }
        if (!detail_.isEmpty() && detail_ != stageText) {
            descParts << detail_;
        }
        if (progressMode_) {
            descParts << QStringLiteral("进度 %1%").arg(completed_ ? 100 : percent_);
        }
        if (completed_) {
            descParts << QStringLiteral("已完成");
        }
        desc = descParts.join(QStringLiteral("，"));
        tipLines << name;
        if (!detail_.isEmpty()) {
            tipLines << detail_;
        }
        if (!stageText.isEmpty()) {
            tipLines << stageText;
        }
        if (progressMode_) {
            tipLines << QStringLiteral("进度 %1%").arg(completed_ ? 100 : percent_);
        }
        if (completed_) {
            tipLines << QStringLiteral("预览已就绪");
        }
    } else {
        QStringList nameParts;
        nameParts << (title_.isEmpty() ? QStringLiteral("正在加载") : title_);
        if (!fileDisplay.isEmpty()) {
            nameParts << fileDisplay;
        }
        if (showQueue) {
            nameParts << QStringLiteral("第 %1 / %2 个文件").arg(queueCurrent_).arg(queueTotal_);
        }
        name = nameParts.join(QStringLiteral(" · "));
        QStringList descParts;
        if (!stageText.isEmpty()) {
            descParts << stageText;
        }
        if (!detail_.isEmpty() && detail_ != fileDisplay && detail_ != stageText) {
            descParts << detail_;
        }
        if (progressMode_) {
            descParts << QStringLiteral("进度 %1%").arg(completed_ ? 100 : percent_);
        }
        if (completed_) {
            descParts << QStringLiteral("已就绪");
        }
        desc = descParts.join(QStringLiteral("，"));
        tipLines << (title_.isEmpty() ? QStringLiteral("正在加载") : title_);
        if (!fileDisplay.isEmpty()) {
            tipLines << fileDisplay;
        }
        if (showQueue) {
            tipLines << QStringLiteral("第 %1 / %2 个文件").arg(queueCurrent_).arg(queueTotal_);
        }
        if (!detail_.isEmpty() && detail_ != fileDisplay) {
            tipLines << detail_;
        }
        if (!stageText.isEmpty()) {
            tipLines << stageText;
        }
        if (progressMode_) {
            tipLines << QStringLiteral("进度 %1%").arg(completed_ ? 100 : percent_);
        }
        if (completed_) {
            tipLines << QStringLiteral("已就绪");
        }
    }
    setAccessibleName(name);
    setAccessibleDescription(desc);
    setToolTip(tipLines.join(QLatin1Char('\n')));
}

bool LoadingOverlay::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == parentWidget()) {
        if (event->type() == QEvent::Resize) {
            syncGeometry();
        } else if (event->type() == QEvent::Show && active_) {
            syncGeometry();
            raise();
            startFrameTimer();
        } else if (event->type() == QEvent::Hide) {
            stopFrameTimer();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LoadingOverlay::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    syncGeometry();
    raise();
    if (active_) {
        startFrameTimer();
    }
}

void LoadingOverlay::hideEvent(QHideEvent* event)
{
    stopFrameTimer();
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

void LoadingOverlay::drawBadge(QPainter& painter, const QRectF& rect, const QColor& accentBg,
                               const QColor& accentBorder, const QColor& accentText,
                               const QColor& iconColor, bool compact) const
{
    const qreal radius = compact ? 10.0 : 12.0;
    painter.setPen(QPen(accentBorder, 1.0));
    painter.setBrush(accentBg);
    painter.drawRoundedRect(rect, radius, radius);

    if (completed_) {
        const qreal size = compact ? 14.0 : 16.0;
        drawCheckMark(painter, rect.center(), size, accentText, checkProgress_, compact ? 2.0 : 2.2);
        return;
    }
    const QString ext = fileExtension();
    if (ext.size() >= 1 && ext.size() <= 4) {
        const QFont extFont = makeUiFont(font(), compact ? 11 : 13, QFont::DemiBold);
        painter.setFont(extFont);
        painter.setPen(accentText);
        painter.drawText(rect, Qt::AlignCenter, ext);
        return;
    }
    // 纸页图标（16×20；紧凑 13×16）
    const qreal w = compact ? 13.0 : 16.0;
    const qreal h = compact ? 16.0 : 20.0;
    const QRectF r(rect.center().x() - w / 2.0, rect.center().y() - h / 2.0, w, h);
    const qreal fold = w * 0.32;
    QPainterPath path;
    path.moveTo(r.left(), r.top());
    path.lineTo(r.right() - fold, r.top());
    path.lineTo(r.right(), r.top() + fold);
    path.lineTo(r.right(), r.bottom());
    path.lineTo(r.left(), r.bottom());
    path.closeSubpath();
    path.moveTo(r.right() - fold, r.top());
    path.lineTo(r.right() - fold, r.top() + fold);
    path.moveTo(r.right() - fold, r.top() + fold);
    path.lineTo(r.right(), r.top() + fold);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(iconColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(path);
}

void LoadingOverlay::paintFullCard(QPainter& painter)
{
    const Palette p = resolvePalette(theme_);
    const QColor cardBg = p.panelBg;
    const QColor scrimBase = p.dark ? p.windowBg : blendColors(p.windowBg, p.text, 0.10);
    QColor scrim = scrimBase;
    scrim.setAlpha(p.dark ? 196 : 172);
    painter.fillRect(rect(), scrim);

    const QColor borderColor = blendColors(p.border, p.text, 0.05);
    const QColor textColor = ensureContrast(p.text, cardBg, 4.5);
    const QColor mutedColor = ensureContrast(p.muted, cardBg, 4.5);
    const QColor accentText = ensureContrast(p.accent, cardBg, 4.5);
    const QColor accentGraphic = ensureContrast(p.accent, cardBg, 3.0);
    const QColor trackColor = blendColors(cardBg, p.accent, p.dark ? 0.18 : 0.14);
    const QColor pendingColor = blendColors(cardBg, p.muted, p.dark ? 0.42 : 0.32);
    const QColor activeLine = withAlpha(accentGraphic, 150);
    const QColor pendingLine = blendColors(cardBg, p.muted, p.dark ? 0.30 : 0.22);

    const QColor badgeBg = withAlpha(p.accent, p.dark ? 32 : 24);
    const QColor badgeBorder = withAlpha(p.accent, p.dark ? 96 : 80);
    const QColor badgeOpaque = compositeOver(badgeBg, cardBg);
    const QColor badgeText = ensureContrast(p.accent, badgeOpaque, 4.5);
    const QColor badgeIcon = ensureContrast(p.accent, badgeOpaque, 3.0);

    qreal cardW = qMin<qreal>(qBound(280.0, static_cast<qreal>(width()) - 48.0, 420.0),
                              static_cast<qreal>(width()) - 16.0);
    if (cardW < 40.0) {
        cardW = qMax<qreal>(40.0, static_cast<qreal>(width()) - 8.0);
    }
    const bool compact = cardW < 300.0;

    const QFont baseFont = font();
    const QFont titleFont = makeUiFont(baseFont, compact ? 14 : 15, QFont::DemiBold);
    const QFont fileFont = makeUiFont(baseFont, compact ? 12 : 13, QFont::Medium);
    const QFont queueFont = makeUiFont(baseFont, 11, QFont::DemiBold);
    const QFont stepFont = makeUiFont(baseFont, compact ? 10 : 11, QFont::Medium);
    const QFont stageFont = makeUiFont(baseFont, compact ? 11 : 12, QFont::Medium);
    const QFont percentFont = makeUiFont(baseFont, compact ? 11 : 12, QFont::DemiBold);
    const qreal titleLineH = compact ? 20.0 : 22.0;
    const qreal fileLineH = compact ? 16.0 : 18.0;

    const QString fileDisplay = baseNameFromPath(fileName_);
    const QString sublineText = !fileDisplay.isEmpty() ? fileDisplay : detail_;
    const bool showQueue = queueTotal_ >= 2 && queueCurrent_ >= 1 && queueCurrent_ <= queueTotal_;
    const bool showSteps = stageTotal_ >= 2 && stageTotal_ <= 4 && stageIndex_ >= 0;
    QString stageRowText;
    if (!stageDetail_.isEmpty() && stageDetail_ != title_) {
        stageRowText = stageDetail_;
    }
    if (stageRowText == sublineText) {
        stageRowText.clear();
    }
    if (stageRowText.isEmpty() && !detail_.isEmpty() && detail_ != sublineText && detail_ != title_) {
        stageRowText = detail_;
    }
    if (stageRowText.isEmpty() && stageIndex_ >= 0 && stageTotal_ > 0) {
        const QString label = stageLabel(stageIndex_, stageTotal_);
        if (label != title_ && label != sublineText) {
            stageRowText = label;
        }
    }
    const bool showStageRow = progressMode_ || !stageRowText.isEmpty() || completed_;

    const QFontMetrics queueMetrics(queueFont);
    const QString queueText = showQueue
        ? QStringLiteral("第 %1 / %2 个文件").arg(queueCurrent_).arg(queueTotal_)
        : QString();
    const qreal queueW = showQueue ? (queueMetrics.horizontalAdvance(queueText) + 16.0) : 0.0;

    const qreal padX = compact ? 16.0 : 24.0;
    const qreal padTop = compact ? 16.0 : 22.0;
    const qreal padBottom = compact ? 16.0 : 22.0;
    const qreal badgeSize = compact ? 36.0 : 44.0;
    const qreal contentW = qMax<qreal>(20.0, cardW - padX * 2.0);

    qreal cursor = padTop;
    const qreal badgeTop = cursor;
    cursor += badgeSize;
    qreal queueTop = 0.0;
    if (showQueue) {
        cursor += compact ? 8.0 : 10.0;
        queueTop = cursor;
        cursor += 20.0;
    }
    cursor += compact ? 10.0 : 12.0;
    const qreal titleTop = cursor;
    cursor += titleLineH;
    qreal sublineTop = -1.0;
    if (!sublineText.isEmpty()) {
        cursor += 2.0;
        sublineTop = cursor;
        cursor += fileLineH;
    }
    qreal stepsTop = -1.0;
    if (showSteps) {
        cursor += compact ? 8.0 : 10.0;
        stepsTop = cursor;
        cursor += 18.0;
    }
    qreal stageTop = -1.0;
    if (showStageRow) {
        cursor += compact ? 6.0 : 8.0;
        stageTop = cursor;
        cursor += 16.0;
    }
    cursor += compact ? 12.0 : 16.0;
    const qreal barTop = cursor;
    cursor += 4.0;
    cursor += padBottom;
    const qreal cardH = cursor;

    qreal cardTop = (static_cast<qreal>(height()) - cardH) / 2.0;
    if (cardTop < 8.0) {
        cardTop = 8.0;
    }
    const QRectF card((static_cast<qreal>(width()) - cardW) / 2.0, cardTop, cardW, cardH);
    const qreal contentLeft = card.left() + padX;
    const qreal radius = compact ? 14.0 : 18.0;

    // 4 层叠层圆角投影（外扩 10/6/3/1，y+7/4/2/1）
    static const qreal kExpand[4] = {10.0, 6.0, 3.0, 1.0};
    static const qreal kYOff[4] = {7.0, 4.0, 2.0, 1.0};
    static const int kAlphaLight[4] = {3, 5, 8, 12};
    static const int kAlphaDark[4] = {12, 20, 28, 36};
    painter.setPen(Qt::NoPen);
    for (int i = 0; i < 4; ++i) {
        const qreal e = kExpand[i];
        const qreal yo = kYOff[i];
        const QRectF shadowRect(card.left() - e, card.top() - e + yo, card.width() + e * 2.0,
                                card.height() + e * 2.0);
        painter.setBrush(QColor(0, 0, 0, p.dark ? kAlphaDark[i] : kAlphaLight[i]));
        painter.drawRoundedRect(shadowRect, radius + e, radius + e);
    }

    painter.setBrush(cardBg);
    painter.setPen(QPen(borderColor, 1.0));
    painter.drawRoundedRect(card, radius, radius);

    // 文件类型徽标
    const QRectF badgeRect(card.center().x() - badgeSize / 2.0, card.top() + badgeTop, badgeSize,
                           badgeSize);
    drawBadge(painter, badgeRect, badgeBg, badgeBorder, badgeText, badgeIcon, compact);

    // 队列胶囊
    if (showQueue) {
        const QRectF qr(card.center().x() - queueW / 2.0, card.top() + queueTop, queueW, 20.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(badgeBg);
        painter.drawRoundedRect(qr, 10.0, 10.0);
        painter.setFont(queueFont);
        painter.setPen(badgeText);
        painter.drawText(qr, Qt::AlignCenter, queueText);
    }

    // 标题
    painter.setFont(titleFont);
    painter.setPen(textColor);
    const QFontMetrics titleMetrics(titleFont);
    const QString titleElided = titleMetrics.elidedText(title_, Qt::ElideRight, qMax(10, int(contentW)));
    painter.drawText(QRectF(contentLeft, card.top() + titleTop, contentW, titleLineH),
                     Qt::AlignHCenter | Qt::AlignVCenter, titleElided);

    // 文件名 / 说明副行
    if (sublineTop >= 0.0) {
        painter.setFont(fileFont);
        painter.setPen(mutedColor);
        const QFontMetrics fileMetrics(fileFont);
        const QString subElided = !fileDisplay.isEmpty()
            ? elideMiddleKeepExtension(fileMetrics, sublineText, qMax(10, int(contentW)))
            : fileMetrics.elidedText(sublineText, Qt::ElideRight, qMax(10, int(contentW)));
        painter.drawText(QRectF(contentLeft, card.top() + sublineTop, contentW, fileLineH),
                         Qt::AlignHCenter | Qt::AlignVCenter, subElided);
    }

    // 步骤条：排队 · 读取 · 解析 · 准备
    if (showSteps) {
        const int n = qMin(stageTotal_, 4);
        QStringList labels;
        for (int i = 0; i < n; ++i) {
            labels.append(stageLabel(i, stageTotal_));
        }
        const QFontMetrics stepMetrics(stepFont);
        const qreal dotSize = 6.0;
        const qreal dotGap = 6.0;
        qreal itemGap = 14.0;
        auto measure = [&](qreal gap) {
            qreal w = 0.0;
            for (int i = 0; i < n; ++i) {
                w += dotSize + dotGap + stepMetrics.horizontalAdvance(labels.at(i));
                if (i < n - 1) {
                    w += gap;
                }
            }
            return w;
        };
        qreal totalW = measure(itemGap);
        if (totalW > contentW && n > 1) {
            const qreal itemsW = totalW - itemGap * (n - 1);
            itemGap = qMax<qreal>(4.0, (contentW - itemsW) / (n - 1));
            totalW = measure(itemGap);
        }
        qreal x = contentLeft + qMax<qreal>(0.0, (contentW - totalW) / 2.0);
        const qreal stepsY = card.top() + stepsTop;
        const qreal cy = stepsY + 9.0;
        QPainterPath activeDots;
        QPainterPath pendingDots;
        QPainterPath activeLines;
        QPainterPath pendingLines;
        painter.setFont(stepFont);
        for (int i = 0; i < n; ++i) {
            const bool active = i <= stageIndex_;
            const QRectF dotRect(x, cy - 3.0, dotSize, dotSize);
            if (active) {
                activeDots.addEllipse(dotRect);
            } else {
                pendingDots.addEllipse(dotRect);
            }
            x += dotSize + dotGap;
            const qreal lw = stepMetrics.horizontalAdvance(labels.at(i));
            painter.setPen(active ? accentText : mutedColor);
            painter.drawText(QRectF(x, stepsY, lw + 2.0, 18.0), Qt::AlignLeft | Qt::AlignVCenter,
                             labels.at(i));
            x += lw;
            if (i < n - 1) {
                const qreal lineStart = x + 4.0;
                const qreal lineEnd = x + itemGap - 4.0;
                if (lineEnd > lineStart) {
                    QPainterPath& lines = i < stageIndex_ ? activeLines : pendingLines;
                    lines.moveTo(lineStart, cy);
                    lines.lineTo(lineEnd, cy);
                }
                x += itemGap;
            }
        }
        painter.setPen(Qt::NoPen);
        if (!pendingDots.isEmpty()) {
            painter.setBrush(pendingColor);
            painter.drawPath(pendingDots);
        }
        if (!activeDots.isEmpty()) {
            painter.setBrush(accentGraphic);
            painter.drawPath(activeDots);
        }
        painter.setBrush(Qt::NoBrush);
        if (!pendingLines.isEmpty()) {
            painter.setPen(QPen(pendingLine, 1.0));
            painter.drawPath(pendingLines);
        }
        if (!activeLines.isEmpty()) {
            painter.setPen(QPen(activeLine, 1.0));
            painter.drawPath(activeLines);
        }
    }

    // 阶段行：左侧阶段说明 + 右侧定宽百分比
    if (stageTop >= 0.0) {
        const qreal stageY = card.top() + stageTop;
        const QFontMetrics pctMetrics(percentFont);
        const qreal pctW = pctMetrics.horizontalAdvance(QStringLiteral("100%"));
        const bool showPct = progressMode_;
        const qreal leftW = showPct ? qMax<qreal>(10.0, contentW - pctW - 8.0) : contentW;
        if (!stageRowText.isEmpty()) {
            const QFontMetrics stageMetrics(stageFont);
            painter.setFont(stageFont);
            painter.setPen(mutedColor);
            const QString st = stageMetrics.elidedText(stageRowText, Qt::ElideRight, qMax(10, int(leftW)));
            painter.drawText(QRectF(contentLeft, stageY, leftW, 16.0),
                             Qt::AlignLeft | Qt::AlignVCenter, st);
        }
        if (showPct) {
            const int shown = completed_ ? 100 : qBound(0, qRound(displayedPercent_), 100);
            painter.setFont(percentFont);
            painter.setPen(accentText);
            painter.drawText(QRectF(contentLeft + contentW - pctW, stageY, pctW, 16.0),
                             Qt::AlignRight | Qt::AlignVCenter,
                             QStringLiteral("%1%").arg(shown));
        }
    }

    // 进度条 4px r2
    const QRectF trackRect(contentLeft, card.top() + barTop, contentW, 4.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(trackColor);
    painter.drawRoundedRect(trackRect, 2.0, 2.0);
    if (progressMode_) {
        const qreal frac = qBound(0.0, completed_ ? 100.0 : displayedPercent_, 100.0) / 100.0;
        const qreal fillW = contentW * frac;
        if (fillW > 0.01) {
            painter.setBrush(accentGraphic);
            painter.drawRoundedRect(QRectF(contentLeft, trackRect.top(), fillW, trackRect.height()),
                                    2.0, 2.0);
        }
    } else if (!reduceMotion_ && motionClock_.isValid() && motionClock_.elapsed() > 0) {
        const qreal elapsed = static_cast<qreal>(motionClock_.elapsed() % kIndeterminateCardMs);
        const qreal eased = easeInOutCubic(elapsed / static_cast<qreal>(kIndeterminateCardMs));
        const qreal segW = qMin<qreal>(contentW, qBound<qreal>(56.0, contentW * 0.3, 112.0));
        const qreal x = eased * (contentW - segW);
        painter.setBrush(accentGraphic);
        painter.drawRoundedRect(QRectF(contentLeft + x, trackRect.top(), segW, trackRect.height()),
                                2.0, 2.0);
    }

    // 仅键盘焦点显示 2px accent 外环（偏移 2px）
    if (hasFocus() && focusOnShow_ && presentation_ == Presentation::FullCard) {
        const QColor focusColor = ensureContrast(p.accent, scrimBase, 3.0);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(focusColor, 2.0));
        painter.drawRoundedRect(card.adjusted(-3.0, -3.0, 3.0, 3.0), radius + 3.0, radius + 3.0);
    }
}

void LoadingOverlay::paintPreviewPill(QPainter& painter)
{
    const Palette p = resolvePalette(theme_);
    const qreal winW = static_cast<qreal>(width());
    qreal pillW = qMin<qreal>(360.0, winW - 24.0);
    if (pillW < 80.0) {
        pillW = qMax<qreal>(60.0, winW - 16.0);
    }
    const bool compact = pillW < 260.0;
    if (compact) {
        pillW = qMax<qreal>(60.0, winW - 16.0);
    }
    const qreal pillH = compact ? 32.0 : 36.0;
    const qreal radius = compact ? 16.0 : 18.0;
    const QRectF pill((winW - pillW) / 2.0, 12.0, pillW, pillH);

    QColor bg = p.panelBg;
    bg.setAlpha(244);
    const QColor bgOpaque = compositeOver(bg, p.windowBg);
    const QColor borderColor = blendColors(p.border, p.text, 0.05);
    const QColor textColor = ensureContrast(p.text, bgOpaque, 4.5);
    const QColor accentText = ensureContrast(p.accent, bgOpaque, 4.5);
    const QColor accentGraphic = ensureContrast(p.accent, bgOpaque, 3.0);
    const QColor trackColor = blendColors(bgOpaque, p.accent, p.dark ? 0.18 : 0.14);

    // 2 层投影（黑 α16 亮 / α32 暗）
    const int shadowAlpha = p.dark ? 32 : 16;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, qRound(shadowAlpha * 0.55)));
    painter.drawRoundedRect(QRectF(pill.left() - 3.0, pill.top() - 1.0, pill.width() + 6.0,
                                   pill.height() + 6.0),
                            radius + 3.0, radius + 3.0);
    painter.setBrush(QColor(0, 0, 0, shadowAlpha));
    painter.drawRoundedRect(QRectF(pill.left() - 1.0, pill.top(), pill.width() + 2.0,
                                   pill.height() + 2.0),
                            radius + 1.0, radius + 1.0);
    painter.setBrush(bg);
    painter.setPen(QPen(borderColor, 1.0));
    painter.drawRoundedRect(pill, radius, radius);

    const qreal padX = 14.0;
    const qreal rowCenterY = pill.top() + (pillH - 6.0) / 2.0;
    const qreal dotCx = pill.left() + padX + 3.0;
    if (completed_) {
        drawCheckMark(painter, QPointF(dotCx, rowCenterY), compact ? 10.0 : 11.0, accentGraphic,
                      checkProgress_, 1.8);
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(accentGraphic);
        painter.drawEllipse(QRectF(dotCx - 3.0, rowCenterY - 3.0, 6.0, 6.0));
    }

    const QFont labelFont = makeUiFont(font(), 12, QFont::Medium);
    const QFont pctFont = makeUiFont(font(), 12, QFont::DemiBold);
    const QFontMetrics pctMetrics(pctFont);
    const bool showPercent = progressMode_;
    const int shown = completed_ ? 100 : qBound(0, qRound(displayedPercent_), 99);
    const qreal pctW = showPercent ? pctMetrics.horizontalAdvance(QStringLiteral("100%")) : 0.0;
    QString label;
    if (compact) {
        label = completed_ ? QStringLiteral("预览已就绪") : QStringLiteral("渲染中");
    } else if (completed_) {
        label = (title_.isEmpty() || title_.startsWith(QStringLiteral("正在渲染预览")))
            ? QStringLiteral("预览已就绪")
            : title_;
    } else {
        label = title_.isEmpty() ? QStringLiteral("正在渲染预览") : title_;
    }
    const qreal labelX = dotCx + 3.0 + 8.0;
    const qreal labelRight = pill.right() - padX - (showPercent ? pctW + 10.0 : 0.0);
    const qreal labelW = qMax<qreal>(10.0, labelRight - labelX);
    const QFontMetrics labelMetrics(labelFont);
    const QString labelElided = labelMetrics.elidedText(label, Qt::ElideRight, qMax(10, int(labelW)));
    painter.setFont(labelFont);
    painter.setPen(textColor);
    painter.drawText(QRectF(labelX, rowCenterY - 8.0, labelW, 16.0),
                     Qt::AlignLeft | Qt::AlignVCenter, labelElided);
    if (showPercent) {
        painter.setFont(pctFont);
        painter.setPen(accentText);
        painter.drawText(QRectF(pill.right() - padX - pctW, rowCenterY - 8.0, pctW, 16.0),
                         Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("%1%").arg(shown));
    }

    // 下方细条 2px r1，宽胶囊宽 - 28
    const QRectF barRect(pill.left() + padX, pill.bottom() - 6.0, pillW - padX * 2.0, 2.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(trackColor);
    painter.drawRoundedRect(barRect, 1.0, 1.0);
    if (progressMode_) {
        const qreal pct = completed_ ? 100.0 : qBound<qreal>(0.0, displayedPercent_, 99.0);
        const qreal fillW = barRect.width() * pct / 100.0;
        if (fillW > 0.01) {
            painter.setBrush(accentGraphic);
            painter.drawRoundedRect(QRectF(barRect.left(), barRect.top(), fillW, barRect.height()),
                                    1.0, 1.0);
        }
    } else if (!reduceMotion_ && motionClock_.isValid() && motionClock_.elapsed() > 0) {
        const qreal elapsed = static_cast<qreal>(motionClock_.elapsed() % kIndeterminatePillMs);
        const qreal eased = easeInOutCubic(elapsed / static_cast<qreal>(kIndeterminatePillMs));
        const qreal segW = qMin<qreal>(barRect.width(), qMin<qreal>(88.0, barRect.width() * 0.3));
        const qreal x = eased * (barRect.width() - segW);
        painter.setBrush(accentGraphic);
        painter.drawRoundedRect(QRectF(barRect.left() + x, barRect.top(), segW, barRect.height()),
                                1.0, 1.0);
    }
}

void LoadingOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setOpacity(qBound(0.0, opacity_, 1.0));
    if (presentation_ == Presentation::PreviewPill) {
        paintPreviewPill(painter);
    } else {
        paintFullCard(painter);
    }
}

} // namespace qingmo
