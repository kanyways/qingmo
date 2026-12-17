// QingMo - 可复用加载遮罩（卡片 + 自绘 spinner + 可选确定性进度条）
#pragma once

#include "theme.h"

#include <QPointer>
#include <QTimer>
#include <QWidget>

class QEvent;
class QVariantAnimation;

namespace qingmo {

/**
 * 覆盖父控件区域的加载遮罩。
 *
 * 视觉：半透明主题遮罩 + 居中圆角卡片（细边线、柔和投影）+ 自绘旋转弧形 spinner
 * + 标题/说明文本；确定性进度模式额外绘制细圆角进度条与百分比。
 * 交互：显示时拦截鼠标/滚轮/键盘并默认抢占焦点；可通过 setFocusOnShow(false) 保留编辑焦点。
 * 动效：QTimer 16ms 驱动 spinner 旋转（约 60fps）；QINGMO_REDUCE_MOTION 非 0/true 时静止，
 * 淡出直接隐藏。亮/暗主题均由 Theme token 推导并经 ensureContrast 保证文本对比度。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class LoadingOverlay : public QWidget
{
    Q_OBJECT

public:
    /**
     * 构造遮罩并覆盖 parent 当前区域；parent 尺寸变化时自动跟随。
     * @param parent 被覆盖的父控件（不能为空时覆盖其 rect）；可为 nullptr。
     */
    explicit LoadingOverlay(QWidget* parent = nullptr);
    ~LoadingOverlay() override;

    /**
     * 设置亮/暗主题 token，立即重绘。
     * @param theme 当前主题。
     */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    const Theme& theme() const { return theme_; }

    /** 显示遮罩时是否抢占键盘焦点（默认 true；预览区进度遮罩设为 false 避免打断编辑）。 */
    void setFocusOnShow(bool enabled);
    bool focusOnShow() const { return focusOnShow_; }

    /** 预留最短展示时长设置（毫秒，0 表示不延迟）；由调用方（如 DocumentTab）负责计时。 */
    void setMinimumVisibleMs(int ms);
    int minimumVisibleMs() const { return minimumVisibleMs_; }

    /**
     * 显示不确定态：spinner + 标题 + 可选说明。
     * @param title 标题（如“正在加载文档…”）。
     * @param detail 说明（可为空）。
     */
    void showIndeterminate(const QString& title, const QString& detail = QString());

    /**
     * 显示确定性进度态：spinner + 标题 + 可选说明 + 进度条 + 百分比。
     * @param title 标题（如“正在渲染预览 3/12”）。
     * @param percent 进度百分比（0–100，越界自动钳制）。
     * @param detail 说明（可为空）。
     */
    void showProgress(const QString& title, int percent, const QString& detail = QString());

    /** 立即隐藏（停止动画与定时器、恢复焦点）；等价于 hideNow()。 */
    void hide();
    /** 立即隐藏（停止动画与定时器、恢复焦点）。 */
    void hideNow();
    /**
     * 平滑淡出后隐藏；减少动效或不可见时等价于 hideNow()。
     * @param durationMs 淡出时长（毫秒，默认 140）。
     */
    void hideAnimated(int durationMs = 140);

    /** 是否处于激活（显示或淡出）状态。 */
    bool isActive() const { return active_; }
    /** 当前是否为确定性进度模式。 */
    bool isProgressMode() const { return progressMode_; }
    /** 当前标题文本。 */
    QString title() const { return title_; }
    /** 当前说明文本。 */
    QString detail() const { return detail_; }
    /** 当前进度百分比（0–100）。 */
    int progress() const { return percent_; }
    /** spinner 定时器是否在运行（减少动效或隐藏时为 false）。 */
    bool isAnimationRunning() const { return spinnerTimer_.isActive(); }
    /** 当前进程是否启用了减少动效。 */
    bool isReduceMotion() const { return reduceMotion_; }
    /** 是否正在淡出。 */
    bool isFading() const { return fading_; }

    /** 读取 QINGMO_REDUCE_MOTION 环境变量（非空且不为 0/false 视为减少动效）。 */
    static bool reduceMotionEnabled();

signals:
    /** 遮罩激活状态变化（显示/隐藏）时发出。 */
    void visibilityChanged(bool active);

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    bool focusNextPrevChild(bool next) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void syncGeometry();
    void showInternal();
    void startSpinner();
    void stopSpinner();
    void updateAccessibleText();
    void drawSpinner(QPainter& painter, const QRectF& rect, const QColor& trackColor,
                     const QColor& arcColor) const;

    Theme theme_;
    bool themeSet_ = false;
    bool focusOnShow_ = true;
    int minimumVisibleMs_ = 0;
    bool progressMode_ = false;
    bool active_ = false;
    bool reduceMotion_ = false;
    bool fading_ = false;
    QString title_;
    QString detail_;
    int percent_ = 0;
    qreal angleDeg_ = 0.0;
    qreal opacity_ = 1.0;
    QTimer spinnerTimer_;
    QVariantAnimation* fadeAnimation_ = nullptr;
    QPointer<QWidget> previousFocus_;
};

} // namespace qingmo
