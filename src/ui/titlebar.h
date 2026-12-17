// QingMo - 自绘无边框标题栏（应用图标 + 菜单 + 圆形窗口控制按钮）
#pragma once

#include <QColor>
#include <QWidget>

class QLabel;
class QMenuBar;
class QToolButton;
class QWindow;

namespace qingmo {

class TitleBar : public QWidget
{
    Q_OBJECT

public:
    explicit TitleBar(QMenuBar* menuBar, QWidget* parent = nullptr);

    /**
     * 尝试通过平台系统接口开始窗口拖动（Qt 5.15 QWindow::startSystemMove）。
     * Wayland 下客户端无法直接 move 窗口，必须走该接口；X11/Windows/macOS
     * 返回 false（不支持或窗口不可见）时调用方回退到手工拖动。
     * @param window 目标顶层窗口的 QWindow 句柄，可为 nullptr。
     * @return 已交给系统拖动返回 true；否则返回 false。
     */
    static bool tryStartSystemMove(QWindow* window);

signals:
    void minimizeRequested();
    void maximizeRestoreRequested();
    void closeRequested();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    QLabel* iconLabel_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QWidget* minButton_ = nullptr;
    QWidget* maxButton_ = nullptr;
    QWidget* closeButton_ = nullptr;
    bool dragging_ = false;
    bool systemMoveAttempted_ = false;
    QPoint dragStartGlobal_;
    QPoint dragOffset_;
};

} // namespace qingmo
