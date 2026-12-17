// QingMo - 可复用加载遮罩（「纸页·墨线」主卡 / 预览胶囊，纯 QPainter 自绘）
#pragma once

#include "theme.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QEvent;
class QColor;
class QPainter;
class QRectF;
class QVariantAnimation;

namespace qingmo {

/**
 * 覆盖父控件区域的加载浮层，支持两种展示形态：
 * - FullCard：整页半透明 scrim + 居中「纸页」卡片，含文件类型徽标、队列胶囊、
 *   标题/文件名、真实阶段步骤条、阶段说明与百分比、圆角进度条；默认阻断输入并可选抢占焦点。
 * - PreviewPill：顶部居中非阻塞胶囊（无 scrim、鼠标穿透、不抢占焦点），仅展示预览渲染进度。
 *
 * 视觉：所有颜色均由 Theme token 推导并经 ensureContrast 保证对比度；投影采用多层圆角矩形，
 * 不使用 QGraphicsEffect / 模糊特效；完全由 QPainter 自绘，无子控件。
 * 动效：进度使用 QVariantAnimation 平滑插值（180ms OutCubic，100% 用 200ms，不超前于真实目标）；
 * 不确定态移动段按 InOutCubic 循环；完成时描边对勾 220ms，停留 200ms 后淡出；
 * 16ms QTimer 仅调用 update()，隐藏/完成/减少动效时停表。
 * 减少动效：QINGMO_REDUCE_MOTION 非 0/true 时插值、移动段、对勾描边与淡出全部停止，数值直跳；
 * 完成态静态停留 120ms 后 hideNow；isAnimationRunning() 恒为 false。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class LoadingOverlay : public QWidget
{
    Q_OBJECT

public:
    /**
     * 浮层展示形态。
     * FullCard：整页主遮罩卡片（默认；兼容既有调用）。
     * PreviewPill：预览区顶部非阻塞胶囊。
     */
    enum class Presentation {
        FullCard,
        PreviewPill
    };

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

    /**
     * 切换展示形态；默认 FullCard。
     * PreviewPill 会自动设置 NoFocus 与鼠标穿透（WA_TransparentForMouseEvents），
     * 切回 FullCard 时恢复基于 focusOnShow_ 的焦点策略与输入拦截。
     * @param presentation 目标形态。
     */
    void setPresentation(Presentation presentation);
    /** 返回当前展示形态。 */
    Presentation presentation() const { return presentation_; }

    /** 显示遮罩时是否抢占键盘焦点（默认 true；预览区遮罩设为 false 避免打断编辑；PreviewPill 恒不抢焦点）。 */
    void setFocusOnShow(bool enabled);
    /** 返回是否在显示时抢占焦点。 */
    bool focusOnShow() const { return focusOnShow_; }

    /** 预留最短展示时长设置（毫秒，0 表示不延迟）；由调用方（如 DocumentTab）负责计时。 */
    void setMinimumVisibleMs(int ms);
    /** 返回预留的最短展示时长（毫秒）。 */
    int minimumVisibleMs() const { return minimumVisibleMs_; }

    /**
     * 设置当前文件名（用于主卡副标题中间省略并保留扩展名、徽标推导与无障碍文案）。
     * 传入空字符串可清除；不会主动显示或隐藏遮罩。
     * @param fileName 文件名或完整路径（界面只展示基名）。
     * @param extension 可选显式扩展名（不带点，如 "md"）；为空时从 fileName 末尾推导。
     */
    void setFileInfo(const QString& fileName, const QString& extension = QString());
    /** 返回设置的文件名（未经截断）。 */
    QString fileName() const { return fileName_; }
    /** 返回规范化的大写扩展名（优先显式扩展名，否则从 fileName 末尾推导；无则为空）。 */
    QString fileExtension() const;

    /**
     * 设置多文件队列信息；total >= 2 且 current 在 1..total 内时显示队列胶囊。
     * @param current 当前文件序号（从 1 开始）；小于 1 或 total < 2 时隐藏胶囊。
     * @param total 队列文件总数。
     */
    void setQueueInfo(int current, int total);
    /** 返回当前文件序号（从 1 开始，未设置为 0）。 */
    int queueCurrent() const { return queueCurrent_; }
    /** 返回队列文件总数（未设置为 0）。 */
    int queueTotal() const { return queueTotal_; }

    /**
     * 设置真实加载阶段（驱动步骤条与阶段说明；仅由真实阶段信号调用）。
     * @param index 当前阶段序号（从 0 开始；传入负数隐藏步骤条）。
     * @param total 阶段总数（2..4 时对应 排队/读取/解析/准备 步骤条）。
     * @param detail 阶段说明文案（如“正在读取文件 · 1.2 MB”），可为空。
     */
    void setStage(int index, int total, const QString& detail = QString());
    /** 返回当前阶段序号（负数表示未设置）。 */
    int stageIndex() const { return stageIndex_; }
    /** 返回阶段总数。 */
    int stageTotal() const { return stageTotal_; }
    /** 返回阶段说明文案。 */
    QString stageDetail() const { return stageDetail_; }

    /**
     * 切换到完成态：进度置 100%、徽标显示对勾；真实完成后调用。
     * 非减少动效下播放 220ms 描边，再停留 200ms 后自动淡出（主卡 160ms / 胶囊 120ms）；
     * 减少动效下静态显示并停留 120ms 后 hideNow。未激活时仅记录状态，不启动计时。
     * @param completed true 进入完成态；false 取消完成态与计时。
     */
    void setCompleted(bool completed);
    /** 返回是否处于完成态。 */
    bool isCompleted() const { return completed_; }

    /**
     * 显示完成态并自动走完成停留/淡出流程。
     * @param title 完成标题；为空时使用“已就绪”（主卡）或“预览已就绪”（胶囊）。
     * @param detail 完成说明；为空时保留原说明。
     */
    void showCompleted(const QString& title = QString(), const QString& detail = QString());

    /**
     * 显示不确定态：徽标 + 标题 + 可选说明 + 阶段信息 + 不确定进度条。
     * @param title 标题（如“正在加载文档…”）。
     * @param detail 说明（可为空）。
     */
    void showIndeterminate(const QString& title, const QString& detail = QString());

    /**
     * 显示确定性进度态：徽标 + 标题 + 可选说明 + 阶段信息 + 进度条 + 百分比。
     * progress() 立即返回真实目标值；界面显示值由 displayedPercent() 平滑插值且不超前目标。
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
    /** 当前进度目标百分比（0–100，真实值，不受显示插值影响）。 */
    int progress() const { return percent_; }
    /** 当前用于绘制的平滑显示进度（0–100，不会超前于真实目标）。 */
    qreal displayedPercent() const { return displayedPercent_; }
    /** 16ms 帧定时器是否在运行（减少动效、完成态或隐藏时为 false）。 */
    bool isAnimationRunning() const { return frameTimer_.isActive(); }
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
    void startFrameTimer();
    void stopFrameTimer();
    void startProgressAnimation(int target, int durationMs);
    void cancelCompletionSequence();
    void updateAccessibleText();
    void paintFullCard(QPainter& painter);
    void paintPreviewPill(QPainter& painter);
    void drawBadge(QPainter& painter, const QRectF& rect, const QColor& accentBg, const QColor& accentBorder,
                   const QColor& accentText, const QColor& iconColor, bool compact) const;

    Theme theme_;
    bool themeSet_ = false;
    Presentation presentation_ = Presentation::FullCard;
    bool focusOnShow_ = true;
    int minimumVisibleMs_ = 0;
    bool progressMode_ = false;
    bool active_ = false;
    bool reduceMotion_ = false;
    bool fading_ = false;
    bool completed_ = false;
    QString title_;
    QString detail_;
    QString fileName_;
    QString extension_;
    int queueCurrent_ = 0;
    int queueTotal_ = 0;
    int stageIndex_ = -1;
    int stageTotal_ = 0;
    QString stageDetail_;
    QString lastAccessibleKey_;
    int percent_ = 0;
    qreal displayedPercent_ = 0.0;
    qreal checkProgress_ = 0.0;
    qreal opacity_ = 1.0;
    QTimer frameTimer_;
    QTimer completionHoldTimer_;
    QVariantAnimation* progressAnimation_ = nullptr;
    QVariantAnimation* checkAnimation_ = nullptr;
    QVariantAnimation* fadeAnimation_ = nullptr;
    QElapsedTimer motionClock_;
    QPointer<QWidget> previousFocus_;
};

} // namespace qingmo
