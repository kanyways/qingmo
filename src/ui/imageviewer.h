// QingMo - 图片 / 图表全屏沉浸查看器（缩放、平移、适应窗口、悬浮胶囊 HUD）
#pragma once

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QList>
#include <QMetaObject>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QScreen>
#include <QSize>
#include <QString>

class QAction;
class QCloseEvent;
class QContextMenuEvent;
class QEvent;
class QGraphicsOpacityEffect;
class QKeyEvent;
class QMenu;
class QPainter;
class QResizeEvent;
class QScreen;
class QShowEvent;
class QTimer;
class QVariantAnimation;
class QWidget;

namespace qingmo {

class ViewerCanvas;
class CapsuleOverlay;
class OverlayShadow;
class HintPill;
class CapsuleButton;
class CapsuleSeparator;
class ViewerLabel;
class ErrorGlyph;

/** 查看器视觉令牌（按亮 / 暗主题成对定义，取值为 UX 定稿的中性色）。 */
struct ViewerTokens {
    QColor canvas;
    QColor checkerA;
    QColor checkerB;
    QColor imageOutline;
    QColor imageShadow;
    QColor overlayFill;
    QColor overlayBorder;
    QColor overlayShadow;
    QColor textPrimary;
    QColor textSecondary;
    QColor hoverBg;
    QColor pressedBg;
    QColor activeBg;
    QColor activeBorder;
    QColor separator;
    QColor focusRing;
};

/**
 * 图片 / 图表全屏沉浸查看器。
 *
 * 形态：全屏无边框无系统标题栏（保留 windowTitle 属性与 accessibleName），
 * 画面为唯一主角，底部悬浮单一玻璃质感胶囊 HUD（自动隐藏 / 鼠标按键滚轮唤回 /
 * Tab 纯图模式），首次打开显示操作提示与可见关闭按钮。
 *
 * 交互：显式 offset_/zoom_ 数学模型；滚轮以鼠标为锚点即时缩放；左键拖拽平移；
 * 双击切换适应 / 100%；F/0 适应、1/Ctrl+0 100%、+/- 缩放、方向键平移、
 * Shift+F10/Menu 菜单；Esc 任意焦点状态一次关闭。
 *
 * 关闭：accept()/reject()/done() 统一转 close()，closeEvent 幂等清理并通过
 * QTimer::singleShot(0, qApp, ...) + QPointer 延迟归还焦点；析构再次幂等兜底。
 */
class ImageViewerDialog : public QDialog
{
    Q_OBJECT

public:
    /** 图片单边安全上限（像素）。 */
    static constexpr int kMaxSafeImageEdge = 32768;
    /** 图片总像素安全上限（约 64 MP）。 */
    static constexpr qint64 kMaxSafeImagePixels = 64000000;
    /** 胶囊自动隐藏延迟（毫秒）。 */
    static constexpr int kAutoHideDelayMs = 1800;
    /** 悬浮胶囊视觉高度（像素）。 */
    static constexpr int kCapsuleHeight = 44;

    explicit ImageViewerDialog(const QImage& image, const QString& title, QWidget* parent = nullptr);
    ~ImageViewerDialog() override;

    /** 返回当前显示的图片（保持既有契约；不复制像素）。 */
    QImage image() const;
    /** 返回当前缩放倍率（1.0 为图片逻辑像素 1:1）。 */
    qreal zoomFactor() const { return zoom_; }

    /** 是否处于适应窗口模式。 */
    bool isFitMode() const { return fitMode_; }
    /** 底部悬浮胶囊当前是否可见（淡出结束后返回 false）。 */
    bool isChromeVisible() const;
    /** 是否处于 Tab 纯图模式。 */
    bool isPureImageMode() const { return pureImageMode_; }
    /** 当前适应窗口比例（空图 / 错误态返回安全值 1.0）。 */
    qreal fitScale() const;
    /** 安全留白区域（排除胶囊让位区，视口逻辑坐标）。 */
    QRectF stageRect() const;
    /** 当前图片显示矩形（视口逻辑坐标；100% 附近对齐整数像素）。 */
    QRectF imageRect() const;
    /** 视口坐标映射到图片像素坐标。 */
    QPointF imagePointAt(const QPointF& viewportPoint) const;
    /** 图片是否实际包含非 255 alpha 像素。 */
    bool hasTransparency() const { return hasTransparency_; }
    /** 图片有效且未超出安全上限。 */
    bool hasValidImage() const;
    /** 信息（缩放读数 + 尺寸）是否显示。 */
    bool isInfoVisible() const { return infoVisible_; }
    /** 判断图片尺寸是否在解码 / 渲染安全上限内；超限时通过 reason 返回可读原因。 */
    static bool isWithinSafeImageLimits(const QSize& size, QString* reason = nullptr);

    /** 全屏沉浸式打开入口：选择目标屏幕、单实例替换、进入全屏并聚焦。 */
    void showImmersive();

public slots:
    void zoomIn();
    void zoomOut();
    void resetZoom();
    void fitToWindow();
    /** 唤回悬浮胶囊与光标并重置自动隐藏计时。 */
    void revealChrome();
    /** 切换纯图模式（Tab）：隐藏 / 显示全部控件。 */
    void togglePureImageMode();
    /** 显示 / 隐藏缩放读数与尺寸信息（右键菜单「显示图片信息」）。 */
    void setInfoVisible(bool visible);
    /** 在指定全局坐标弹出右键菜单（右键 / Shift+F10 / Menu）。 */
    void showContextMenuAt(const QPoint& globalPos);
    void accept() override;
    void reject() override;
    void done(int result) override;

signals:
    /** 关闭清理时发出，target 为拟归还焦点的控件（可能为空）。 */
    void focusReturnRequested(QWidget* target);

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool focusNextPrevChild(bool next) override;

private:
    friend class ViewerCanvas;

    void setupUi();
    void applyAppearance();
    void layoutChrome();
    void layoutErrorUi();
    void layoutHint();
    void updateChromeState();
    void updateZoomReadout();
    void updateCursor();
    void cleanup();
    void restoreFocusLater();
    QWidget* resolveFocusTarget() const;
    void updateMenuState();

    // 交互入口（ViewerCanvas / eventFilter 转发）
    void paintCanvas(QPainter& painter, const QRect& rect);
    void handleWheel(const QPointF& pos, const QPoint& angleDelta, const QPoint& pixelDelta);
    void handleMousePress(const QPointF& pos, Qt::MouseButton button);
    void handleMouseMove(const QPointF& pos, Qt::MouseButtons buttons);
    void handleMouseRelease(const QPointF& pos, Qt::MouseButton button);
    void handleDoubleClick(const QPointF& pos);
    bool handleKeyPress(QKeyEvent* event);
    bool isViewerShortcut(const QKeyEvent* event) const;

    // 几何与缩放数学
    qreal clampZoomValue(qreal zoom) const;
    qreal minZoomValue() const;
    QSizeF viewportSize() const;
    QPointF viewportCenter() const;
    QSizeF imageSizeF() const;
    QPointF fitOffset(qreal fit) const;
    QPointF centeredOffsetFor(qreal zoom) const;
    QPointF clampOffsetFor(const QPointF& offset, qreal zoom, const QSizeF& view, const QSizeF& img) const;
    void clampOffset();
    bool canPan() const;
    bool isNearActualSize() const;
    QRectF computedImageRect(bool snapActual) const;
    void applyFitNow();
    void panBy(const QPointF& delta);
    void stopZoomAnimation();
    void startZoomAnimation(qreal targetZoom, const QPointF& targetOffset, bool endsFit,
                            bool useAnchor, const QPointF& anchorView, const QPointF& anchorImage);
    void resetWheelAnchor();
    QString formatZoomPercent(qreal zoom) const;
    QString infoText() const;
    bool detectDarkTheme() const;
    bool reduceMotion() const;
    void drawImageShadow(QPainter& painter, const QRectF& target);
    void drawCheckerboard(QPainter& painter, const QRectF& target, const QRectF& visible);

    // 悬浮胶囊 / 提示条 / 光标
    void revealChromeInternal(bool fromUser, bool dismissHint = true);
    void scheduleAutoHide(int delayMs);
    void scheduleCursorHide(int delayMs);
    void onAutoHideTimeout();
    void onCursorHideTimeout();
    void onHintTimeout();
    void fadeChrome(bool show, bool instant = false);
    void setChromeOpacity(qreal opacity);
    void showInitialHint();
    void showTabHint();
    void hideHint(bool instant);
    void setOverlayHovered(bool hovered);
    void hideChromeForDrag();

    // 右键菜单
    void buildContextMenu();
    void onMenuAboutToShow();
    void onMenuAboutToHide();

    // 多屏
    QScreen* pickTargetScreen() const;
    void connectTargetScreen(QScreen* screen);
    void disconnectScreenSignals();
    void onScreenGeometryChanged();
    void onScreenRemoved(QScreen* screen);
    void onWindowScreenChanged(QScreen* screen);

    QImage image_;
    QString title_;
    QString errorReason_;
    ViewerTokens tokens_;
    bool dark_ = false;
    bool hasError_ = false;
    bool hasTransparency_ = false;
    bool fitMode_ = true;
    bool infoVisible_ = true;
    bool pureImageMode_ = false;
    bool initialHintDismissed_ = false;
    bool tabHintShown_ = false;
    bool chromeTargetVisible_ = true;
    bool overlayHovered_ = false;
    bool menuOpen_ = false;
    bool cursorHidden_ = false;
    bool dragging_ = false;
    bool dragPressed_ = false;
    bool closing_ = false;
    bool cleaned_ = false;
    bool suppressFocusRestore_ = false;
    bool shownOnce_ = false;
    bool hasLastActivityPos_ = false;
    bool wheelAnchorValid_ = false;
    bool hintTargetVisible_ = false;
    bool hintIsTabToast_ = false;
    bool screenRemovedConnected_ = false;

    QPointF offset_;
    qreal zoom_ = 1.0;
    qreal chromeOpacity_ = 1.0;
    qreal hintOpacity_ = 0.0;
    QPointF lastActivityPos_;
    QPointF pressPos_;
    QPointF dragStartOffset_;
    QPointF wheelAnchorView_;
    QPointF wheelAnchorImage_;

    // 离散缩放动画状态
    qreal animZ0_ = 1.0;
    qreal animZ1_ = 1.0;
    QPointF animOrigin0_;
    QPointF animOrigin1_;
    QPointF animAnchorView_;
    QPointF animAnchorImage_;
    bool animAnchored_ = false;

    ViewerCanvas* canvas_ = nullptr;
    ErrorGlyph* errorGlyph_ = nullptr;
    ViewerLabel* errorTitle_ = nullptr;
    ViewerLabel* errorMessage_ = nullptr;
    OverlayShadow* overlayShadow_ = nullptr;
    CapsuleOverlay* overlay_ = nullptr;
    HintPill* hint_ = nullptr;
    CapsuleButton* zoomOutBtn_ = nullptr;
    CapsuleButton* zoomInBtn_ = nullptr;
    CapsuleButton* fitBtn_ = nullptr;
    CapsuleButton* actualBtn_ = nullptr;
    CapsuleButton* closeBtn_ = nullptr;
    CapsuleSeparator* sepZoomMode_ = nullptr;
    CapsuleSeparator* sepModeInfo_ = nullptr;
    CapsuleSeparator* sepInfoClose_ = nullptr;
    ViewerLabel* zoomLabel_ = nullptr;
    ViewerLabel* infoLabel_ = nullptr;

    QTimer* autoHideTimer_ = nullptr;
    QTimer* cursorHideTimer_ = nullptr;
    QTimer* hintTimer_ = nullptr;
    QTimer* wheelAnchorTimer_ = nullptr;
    QVariantAnimation* chromeFadeAnim_ = nullptr;
    QVariantAnimation* hintFadeAnim_ = nullptr;
    QVariantAnimation* zoomAnim_ = nullptr;
    QGraphicsOpacityEffect* overlayOpacity_ = nullptr;
    QGraphicsOpacityEffect* shadowOpacity_ = nullptr;
    QGraphicsOpacityEffect* hintOpacityEffect_ = nullptr;

    QMenu* menu_ = nullptr;
    QAction* menuFitAction_ = nullptr;
    QAction* menuActualAction_ = nullptr;
    QAction* menuShowInfoAction_ = nullptr;
    QAction* menuToggleChromeAction_ = nullptr;
    QAction* menuCloseAction_ = nullptr;

    QPointer<QWidget> returnFocus_;
    QPointer<QScreen> targetScreen_;
    QList<QMetaObject::Connection> screenConnections_;
    QMetaObject::Connection screenRemovedConnection_;
    QMetaObject::Connection windowScreenConnection_;
};

} // namespace qingmo
