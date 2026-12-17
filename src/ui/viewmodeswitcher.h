// QingMo - 视图模式分段切换控件（分屏 / 纯源码 / 即时渲染 / 全预览）
#pragma once

#include "theme.h"
#include "ui/documenttab.h"

#include <QColor>
#include <QRectF>
#include <QVector>
#include <QWidget>

class QButtonGroup;
class QEvent;
class QLayout;
class QToolButton;
class QVariantAnimation;

namespace qingmo {

/**
 * 视图模式分段胶囊控件。
 *
 * 视觉：圆角胶囊底轨 + 4 个互斥分段按钮（分屏 / 源码 / 即时 / 预览），
 * 选中态由父控件自绘的强调色淡底滑块呈现，切换时以缓动动画平滑滑动到新分段；
 * 悬停/按下/焦点均有明确反馈且鼠标移开后立即清除；局部颜色由 Theme token 推导
 * （ensureContrast 保证亮/暗文字对比度 >= 4.5），不修改全局 theme.cpp 样式表。
 * 交互：点击、键盘 Space/Enter 触发 modeRequested；左右方向键/Home/End 在分段间移动焦点；
 * 按钮带 accessibleName 与含快捷键提示的 toolTip。
 * 约束：控件仅请求切换，不直接修改 DocumentTab；由主窗口调用 setMode() 同步真实模式并在失败时回滚。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class ViewModeSwitcher : public QWidget
{
    Q_OBJECT

public:
    /**
     * 构造控件，默认选中分屏模式。
     * @param parent 父控件（通常放入主工具栏/标题栏）。
     */
    explicit ViewModeSwitcher(QWidget* parent = nullptr);
    ~ViewModeSwitcher() override;

    /** 当前选中模式（默认 ViewMode::Split）。 */
    DocumentTab::ViewMode mode() const { return mode_; }
    /**
     * 同步外部真实模式到控件选中态（不发 modeRequested）。
     * @param mode 当前 DocumentTab 的真实模式；切换失败时可用它回滚选中态。
     */
    void setMode(DocumentTab::ViewMode mode);

    /**
     * 标记当前文档是否支持即时渲染。
     * 不可用时“即时”分段置灰并更新提示文案，但仍保持可点击，由主窗口处理失败原因与回滚。
     * @param available true 表示支持即时渲染。
     */
    void setIrAvailable(bool available);
    /** 即时渲染当前是否标记为可用（默认 true）。 */
    bool isIrAvailable() const { return irAvailable_; }

    /**
     * 应用亮/暗主题 token，刷新局部样式与按钮图标色。
     * @param theme 当前主题。
     */
    void setTheme(const Theme& theme);
    /** 当前主题。 */
    const Theme& theme() const { return theme_; }

    /** 返回指定模式对应的分段按钮（供主窗口接入快捷键/测试定位；可能为空仅当非法枚举）。 */
    QToolButton* button(DocumentTab::ViewMode mode) const;
    /** 当前选中滑块矩形（布局完成的终态或动画中间态，父控件坐标系；供测试与无障碍核对）。 */
    QRectF indicatorRect() const { return indicatorRect_; }
    /** 选中滑块是否正在滑动动画中。 */
    bool isIndicatorAnimating() const;

signals:
    /** 用户点击分段或键盘确认请求切换到指定模式。 */
    void modeRequested(DocumentTab::ViewMode mode);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QToolButton* createButton(const QString& objectName, DocumentTab::ViewMode mode, const QString& text);
    void updateButtonTexts();
    void applyThemeToButtons();
    void refreshButtonPolish(QToolButton* button);
    QRectF targetRectForButton(QToolButton* button) const;
    QRectF targetRectForMode(DocumentTab::ViewMode mode) const;
    void applyIndicatorImmediately();
    void animateIndicatorTo(const QRectF& target);
    void updateIndicatorForMode(DocumentTab::ViewMode mode, bool animate);
    void clearHover();

private:
    QButtonGroup* group_ = nullptr;
    QToolButton* splitButton_ = nullptr;
    QToolButton* sourceButton_ = nullptr;
    QToolButton* irButton_ = nullptr;
    QToolButton* previewButton_ = nullptr;
    QVector<QToolButton*> buttons_;
    DocumentTab::ViewMode mode_ = DocumentTab::ViewMode::Split;
    bool irAvailable_ = true;
    Theme theme_;

    // 自绘滑块与动画状态（Pill 位于按钮下层，按钮仅负责文本/焦点/交互）
    QVariantAnimation* indicatorAnim_ = nullptr;
    QRectF indicatorRect_;
    QRectF animStartRect_;
    QRectF animEndRect_;
    int hoveredIndex_ = -1;
    QColor panelBg_;
    QColor borderColor_;
    QColor normalFg_;
    QColor hoverBg_;
    QColor hoverFg_;
    QColor pressedBg_;
    QColor pressedFg_;
    QColor checkedBg_;
    QColor checkedHoverBg_;
    QColor checkedFg_;
    QColor accentBorder_;
    QColor focusColor_;
    QColor unavailableFg_;
};

} // namespace qingmo
