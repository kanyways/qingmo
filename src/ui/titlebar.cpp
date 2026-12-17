// QingMo - 自绘无边框标题栏实现
#include "ui/titlebar.h"

#include "ui/appicons.h"

#include <QAbstractButton>
#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QWindow>

namespace qingmo {

namespace {

/** 圆形窗口控制按钮（黄=最小化、绿=最大化/还原、红=关闭），悬停时提亮。 */
class WindowButton : public QAbstractButton
{
public:
    explicit WindowButton(const QColor& color, const QString& tooltip, QWidget* parent = nullptr)
        : QAbstractButton(parent)
        , color_(color)
    {
        setToolTip(tooltip);
        setAccessibleName(tooltip);
        setCursor(Qt::ArrowCursor);
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(26, 26);
        setAttribute(Qt::WA_Hover, true);
    }

    QSize sizeHint() const override { return QSize(26, 26); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPointF center(width() / 2.0, height() / 2.0);
        QColor fill = color_;
        if (isDown()) {
            fill = color_.darker(115);
        } else if (underMouse()) {
            fill = color_.lighter(112);
        }
        if (underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(fill.red(), fill.green(), fill.blue(), 45));
            p.drawEllipse(center, 10.0, 10.0);
        }
        p.setPen(QPen(fill.darker(112), 0.8));
        p.setBrush(fill);
        p.drawEllipse(center, 6.2, 6.2);
    }

private:
    QColor color_;
};

} // namespace

TitleBar::TitleBar(QMenuBar* menuBar, QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("TitleBar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(46);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 0, 10, 0);
    layout->setSpacing(8);

    iconLabel_ = new QLabel(this);
    iconLabel_->setObjectName(QStringLiteral("BrandIcon"));
    iconLabel_->setPixmap(makeBrandIcon().pixmap(24, 24));
    iconLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    iconLabel_->setFixedSize(24, 24);
    layout->addWidget(iconLabel_);

    titleLabel_ = new QLabel(QStringLiteral("青墨 QingMo"), this);
    titleLabel_->setObjectName(QStringLiteral("TitleLabel"));
    titleLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    layout->addWidget(titleLabel_);
    layout->addSpacing(14);

    menuBar->setNativeMenuBar(false);
    menuBar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    layout->addWidget(menuBar, 0, Qt::AlignVCenter);
    layout->addStretch(1);

    auto* minBtn = new WindowButton(QColor("#F5C542"), QStringLiteral("最小化"), this);
    minBtn->setObjectName(QStringLiteral("MinButton"));
    auto* maxBtn = new WindowButton(QColor("#3ECF8E"), QStringLiteral("最大化 / 还原"), this);
    maxBtn->setObjectName(QStringLiteral("MaxButton"));
    auto* closeBtn = new WindowButton(QColor("#F26D6D"), QStringLiteral("关闭"), this);
    closeBtn->setObjectName(QStringLiteral("CloseButton"));
    minButton_ = minBtn;
    maxButton_ = maxBtn;
    closeButton_ = closeBtn;

    connect(minBtn, &QAbstractButton::clicked, this, &TitleBar::minimizeRequested);
    connect(maxBtn, &QAbstractButton::clicked, this, &TitleBar::maximizeRestoreRequested);
    connect(closeBtn, &QAbstractButton::clicked, this, &TitleBar::closeRequested);

    layout->addWidget(minBtn);
    layout->addWidget(maxBtn);
    layout->addWidget(closeBtn);
}

void TitleBar::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        systemMoveAttempted_ = false;
        dragStartGlobal_ = event->globalPos();
        dragOffset_ = event->globalPos() - window()->frameGeometry().topLeft();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

bool TitleBar::tryStartSystemMove(QWindow* window)
{
    if (!window || !window->isVisible()) {
        return false;
    }
    return window->startSystemMove();
}

void TitleBar::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_ || !(event->buttons() & Qt::LeftButton)) {
        return;
    }
    // 超过拖拽阈值后再启动移动，避免单击/双击被误判为拖动而破坏双击最大化。
    if (!systemMoveAttempted_) {
        const QPoint delta = event->globalPos() - dragStartGlobal_;
        if (delta.manhattanLength() < QApplication::startDragDistance()) {
            event->accept();
            return;
        }
        systemMoveAttempted_ = true;
        QWidget* w = window();
        // Wayland 下必须走系统交互移动；X11/其他平台不支持或返回 false 时回退手工 move。
        if (w && tryStartSystemMove(w->windowHandle())) {
            dragging_ = false;
            event->accept();
            return;
        }
    }
    QWidget* w = window();
    if (!w) {
        return;
    }
    if (w->isMaximized()) {
        const qreal ratio = width() > 0 ? qreal(event->pos().x()) / width() : 0.5;
        w->showNormal();
        const QSize normalSize = w->size();
        dragOffset_ = QPoint(int(normalSize.width() * ratio), 22);
    }
    w->move(event->globalPos() - dragOffset_);
    event->accept();
}

void TitleBar::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = false;
        systemMoveAttempted_ = false;
    }
    QWidget::mouseReleaseEvent(event);
}

void TitleBar::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        emit maximizeRestoreRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

} // namespace qingmo
