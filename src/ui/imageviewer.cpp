// QingMo - 图片 / 图表全屏沉浸查看器实现
#include "ui/imageviewer.h"
#include "editor/codeeditor.h"
#include "ui/documenttab.h"
#include "ui/highfidelitypreviewwidget.h"

#include <QAbstractAnimation>
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCursor>
#include <QEasingCurve>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPolygonF>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QTextBrowser>
#include <QTimer>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <QVector>
#include <QWindow>
#include <QtMath>

#include <cmath>

namespace qingmo {

namespace {

constexpr int kCapsuleBottomOffsetNormal = 24;
constexpr int kCapsuleBottomOffsetCompact = 12;
constexpr int kCapsuleGap = 8;
constexpr int kCursorIdleNormalMs = 2400;
constexpr int kCursorIdlePureMs = 1200;
constexpr int kZoomAnimMs = 140;
constexpr int kChromeFadeInMs = 120;
constexpr int kChromeFadeOutMs = 160;
constexpr int kHintFadeInMs = 120;
constexpr int kHintFadeOutMs = 160;
constexpr int kHintStayMs = 1600;
constexpr int kShadowPad = 28;

QColor rgba(int r, int g, int b, qreal alpha)
{
    return QColor(r, g, b, qRound(qBound<qreal>(0.0, alpha, 1.0) * 255.0));
}

ViewerTokens lightTokens()
{
    ViewerTokens t;
    t.canvas = QColor(QStringLiteral("#E6E9EE"));
    t.checkerA = QColor(QStringLiteral("#DBE0E7"));
    t.checkerB = QColor(QStringLiteral("#EAEDF2"));
    t.imageOutline = rgba(15, 23, 42, 0.14);
    t.imageShadow = rgba(15, 23, 42, 0.20);
    t.overlayFill = rgba(252, 253, 255, 0.90);
    t.overlayBorder = rgba(15, 23, 42, 0.12);
    t.overlayShadow = rgba(15, 23, 42, 0.18);
    t.textPrimary = QColor(QStringLiteral("#1F2328"));
    t.textSecondary = QColor(QStringLiteral("#4F5864"));
    t.hoverBg = rgba(15, 23, 42, 0.06);
    t.pressedBg = rgba(15, 23, 42, 0.11);
    t.activeBg = rgba(15, 23, 42, 0.08);
    t.activeBorder = rgba(15, 23, 42, 0.30);
    t.separator = rgba(15, 23, 42, 0.12);
    t.focusRing = QColor(QStringLiteral("#0969DA"));
    return t;
}

ViewerTokens darkTokens()
{
    ViewerTokens t;
    t.canvas = QColor(QStringLiteral("#0B0D10"));
    t.checkerA = QColor(QStringLiteral("#14171C"));
    t.checkerB = QColor(QStringLiteral("#1C2027"));
    t.imageOutline = rgba(255, 255, 255, 0.12);
    t.imageShadow = rgba(0, 0, 0, 0.55);
    t.overlayFill = rgba(18, 20, 24, 0.84);
    t.overlayBorder = rgba(255, 255, 255, 0.14);
    t.overlayShadow = rgba(0, 0, 0, 0.45);
    t.textPrimary = QColor(QStringLiteral("#F5F6F8"));
    t.textSecondary = QColor(QStringLiteral("#B8C0CC"));
    t.hoverBg = rgba(255, 255, 255, 0.10);
    t.pressedBg = rgba(255, 255, 255, 0.16);
    t.activeBg = rgba(255, 255, 255, 0.14);
    t.activeBorder = rgba(255, 255, 255, 0.32);
    t.separator = rgba(255, 255, 255, 0.14);
    t.focusRing = QColor(QStringLiteral("#6EA9FF"));
    return t;
}

/** 按 QImage::format() 分支检测是否存在非 255 alpha 像素（早停）。 */
bool imageHasTransparentPixels(const QImage& image)
{
    if (image.isNull() || !image.hasAlphaChannel() || image.width() <= 0 || image.height() <= 0) {
        return false;
    }
    const int w = image.width();
    const int h = image.height();
    switch (image.format()) {
    case QImage::Format_ARGB32:
    case QImage::Format_ARGB32_Premultiplied:
        for (int y = 0; y < h; ++y) {
            const uchar* line = image.constScanLine(y);
            const QRgb* pixels = reinterpret_cast<const QRgb*>(line);
            for (int x = 0; x < w; ++x) {
                if (qAlpha(pixels[x]) != 255) {
                    return true;
                }
            }
        }
        return false;
    case QImage::Format_RGBA8888:
    case QImage::Format_RGBA8888_Premultiplied:
        for (int y = 0; y < h; ++y) {
            const uchar* line = image.constScanLine(y);
            for (int x = 0; x < w; ++x) {
                if (line[x * 4 + 3] != 255) {
                    return true;
                }
            }
        }
        return false;
    case QImage::Format_Alpha8:
        for (int y = 0; y < h; ++y) {
            const uchar* line = image.constScanLine(y);
            for (int x = 0; x < w; ++x) {
                if (line[x] != 255) {
                    return true;
                }
            }
        }
        return false;
    default:
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (qAlpha(image.pixel(x, y)) != 255) {
                    return true;
                }
            }
        }
        return false;
    }
}

int measureTextWidth(const QFont& baseFont, const QString& text, int pixelSize, int weight)
{
    QFont f = baseFont;
    f.setPixelSize(pixelSize);
    f.setWeight(weight);
    return QFontMetrics(f).horizontalAdvance(text);
}

} // namespace

// ============================================================================
// 自绘控件
// ============================================================================

/** 铺满对话框的自绘画布：绘制图片 / 棋盘格 / 描边 / 投影，转发输入事件。 */
class ViewerCanvas : public QWidget
{
public:
    explicit ViewerCanvas(ImageViewerDialog* owner)
        : QWidget(owner)
        , owner_(owner)
    {
        setObjectName(QStringLiteral("ImageViewerView"));
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
        setCursor(QCursor(Qt::ArrowCursor));
        setAccessibleName(QStringLiteral("图片查看"));
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        owner_->paintCanvas(painter, rect());
    }

    void wheelEvent(QWheelEvent* event) override
    {
        owner_->handleWheel(event->position(), event->angleDelta(), event->pixelDelta());
        event->accept();
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        owner_->handleMousePress(event->pos(), event->button());
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        owner_->handleMouseMove(event->pos(), event->buttons());
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        owner_->handleMouseRelease(event->pos(), event->button());
        event->accept();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            owner_->handleDoubleClick(event->pos());
        }
        event->accept();
    }

    void contextMenuEvent(QContextMenuEvent* event) override
    {
        owner_->showContextMenuAt(event->globalPos());
        event->accept();
    }

private:
    ImageViewerDialog* owner_ = nullptr;
};

/** 胶囊背景：圆角矩形 + 半透明染色 + 1px 描边。 */
class CapsuleOverlay : public QWidget
{
public:
    explicit CapsuleOverlay(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("ImageViewerOverlay"));
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
        setAccessibleName(QStringLiteral("查看器工具栏"));
    }

    void setTokens(const ViewerTokens& tokens)
    {
        tokens_ = tokens;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (r.width() <= 0.0 || r.height() <= 0.0) {
            return;
        }
        const qreal radius = qMin(r.width(), r.height()) / 2.0;
        painter.setPen(Qt::NoPen);
        painter.setBrush(tokens_.overlayFill);
        painter.drawRoundedRect(r, radius, radius);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(tokens_.overlayBorder, 1.0));
        painter.drawRoundedRect(r, radius, radius);
    }

private:
    ViewerTokens tokens_;
};

/** 胶囊柔和投影：独立透明控件，不参与鼠标命中。 */
class OverlayShadow : public QWidget
{
public:
    explicit OverlayShadow(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("ImageViewerOverlayShadow"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
    }

    void setTokens(const ViewerTokens& tokens)
    {
        tokens_ = tokens;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (width() <= 2 * kShadowPad || height() <= 2 * kShadowPad + 8) {
            return;
        }
        const QRectF inner(kShadowPad, kShadowPad, width() - 2 * kShadowPad, height() - 2 * kShadowPad - 8);
        const qreal totalAlpha = tokens_.overlayShadow.alphaF();
        if (totalAlpha <= 0.0) {
            return;
        }
        const int layers = 18;
        const qreal spread = 24.0;
        const qreal offsetY = 8.0;
        const qreal perLayer = 1.0 - std::pow(qMax(0.0, 1.0 - totalAlpha), 1.0 / layers);
        QColor color = tokens_.overlayShadow;
        color.setAlphaF(perLayer);

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        for (int i = layers - 1; i >= 0; --i) {
            const qreal grow = spread * qreal(i) / qreal(layers - 1);
            const QRectF r = inner.adjusted(-grow, -grow + offsetY, grow, grow + offsetY);
            if (r.width() <= 1.0 || r.height() <= 1.0) {
                continue;
            }
            const qreal radius = qMin(22.0 + grow, qMin(r.width(), r.height()) / 2.0);
            painter.drawRoundedRect(r, radius, radius);
        }
    }

private:
    ViewerTokens tokens_;
};

/** 自绘胶囊按钮：支持图标 / 文本、圆形 / 胶囊底、checkable 激活态、禁用态。 */
class CapsuleButton : public QPushButton
{
public:
    enum class Glyph {
        None,
        Minus,
        Plus,
        Close,
        Fit
    };

    explicit CapsuleButton(QWidget* parent = nullptr)
        : QPushButton(parent)
    {
        setFlat(true);
        setFocusPolicy(Qt::NoFocus);
        setAutoDefault(false);
        setDefault(false);
        setAttribute(Qt::WA_Hover, true);
        setCursor(QCursor(Qt::ArrowCursor));
        connect(this, &QPushButton::pressed, this, [this]() { update(); });
        connect(this, &QPushButton::released, this, [this]() { update(); });
    }

    void setTokens(const ViewerTokens& tokens)
    {
        tokens_ = tokens;
        update();
    }

    void setGlyph(Glyph glyph)
    {
        glyph_ = glyph;
        update();
    }

    void setIconMode(bool iconMode)
    {
        if (iconMode_ == iconMode) {
            return;
        }
        iconMode_ = iconMode;
        update();
    }

    void setCompact(bool compact)
    {
        if (compact_ == compact) {
            return;
        }
        compact_ = compact;
        update();
    }

protected:
    void enterEvent(QEvent* event) override
    {
        QPushButton::enterEvent(event);
        hovered_ = true;
        update();
    }

    void leaveEvent(QEvent* event) override
    {
        QPushButton::leaveEvent(event);
        hovered_ = false;
        update();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        if (!isEnabled()) {
            painter.setOpacity(0.45);
        }

        const QRectF r = QRectF(rect());
        const bool checked = isCheckable() && isChecked();
        const bool hover = hovered_ || underMouse();
        const bool down = isDown();

        QColor bg;
        if (down) {
            bg = tokens_.pressedBg;
        } else if (checked) {
            bg = tokens_.activeBg;
        } else if (hover) {
            bg = tokens_.hoverBg;
        }
        if (bg.isValid() && bg.alpha() > 0) {
            const qreal radius = r.height() / 2.0;
            painter.setPen(Qt::NoPen);
            painter.setBrush(bg);
            painter.drawRoundedRect(r, radius, radius);
        }
        if (checked) {
            const QRectF br = r.adjusted(0.5, 0.5, -0.5, -0.5);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(tokens_.activeBorder, 1.0));
            painter.drawRoundedRect(br, br.height() / 2.0, br.height() / 2.0);
        }

        QColor fg;
        if (!isEnabled()) {
            fg = tokens_.textSecondary;
        } else if (isCheckable()) {
            fg = (checked || hover) ? tokens_.textPrimary : tokens_.textSecondary;
        } else {
            fg = tokens_.textPrimary;
        }

        if (iconMode_) {
            drawGlyph(painter, r.center(), compact_ ? 16.0 : 18.0, fg);
        } else {
            QFont f = font();
            f.setPixelSize(12);
            f.setWeight(checked ? QFont::Bold : QFont::Medium);
            painter.setFont(f);
            painter.setPen(fg);
            painter.drawText(r, Qt::AlignCenter, text());
        }
    }

private:
    void drawGlyph(QPainter& painter, const QPointF& c, qreal size, const QColor& color) const
    {
        const qreal w = size * 0.28;
        const QPen pen(color, size <= 16.0 ? 1.6 : 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        switch (glyph_) {
        case Glyph::Minus:
            painter.drawLine(QPointF(c.x() - w, c.y()), QPointF(c.x() + w, c.y()));
            break;
        case Glyph::Plus:
            painter.drawLine(QPointF(c.x() - w, c.y()), QPointF(c.x() + w, c.y()));
            painter.drawLine(QPointF(c.x(), c.y() - w), QPointF(c.x(), c.y() + w));
            break;
        case Glyph::Close: {
            const qreal d = w * 0.86;
            painter.drawLine(QPointF(c.x() - d, c.y() - d), QPointF(c.x() + d, c.y() + d));
            painter.drawLine(QPointF(c.x() + d, c.y() - d), QPointF(c.x() - d, c.y() + d));
            break;
        }
        case Glyph::Fit: {
            const qreal s = w;
            const qreal a = w * 0.58;
            const qreal l = c.x() - s;
            const qreal t = c.y() - s;
            const qreal rr = c.x() + s;
            const qreal b = c.y() + s;
            QPolygonF tl;
            tl << QPointF(l, t + a) << QPointF(l, t) << QPointF(l + a, t);
            QPolygonF tr;
            tr << QPointF(rr - a, t) << QPointF(rr, t) << QPointF(rr, t + a);
            QPolygonF bl;
            bl << QPointF(l, b - a) << QPointF(l, b) << QPointF(l + a, b);
            QPolygonF br;
            br << QPointF(rr - a, b) << QPointF(rr, b) << QPointF(rr, b - a);
            painter.drawPolyline(tl);
            painter.drawPolyline(tr);
            painter.drawPolyline(bl);
            painter.drawPolyline(br);
            break;
        }
        case Glyph::None:
            break;
        }
    }

    ViewerTokens tokens_;
    Glyph glyph_ = Glyph::None;
    bool iconMode_ = true;
    bool compact_ = false;
    bool hovered_ = false;
};

/** 胶囊内分隔线（1×20px）。 */
class CapsuleSeparator : public QWidget
{
public:
    explicit CapsuleSeparator(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(1, 20);
    }

    void setTokens(const ViewerTokens& tokens)
    {
        tokens_ = tokens;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), tokens_.separator);
    }

private:
    ViewerTokens tokens_;
};

/** 自绘文本标签（Qlabel 子类，保证不受全局 QSS 字号 / 颜色干扰）。 */
class ViewerLabel : public QLabel
{
public:
    explicit ViewerLabel(QWidget* parent = nullptr)
        : QLabel(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
        setAlignment(Qt::AlignCenter);
    }

    void setStyle(const QColor& color, int pixelSize, int weight, Qt::Alignment alignment = Qt::AlignCenter)
    {
        color_ = color;
        pixelSize_ = pixelSize;
        weight_ = weight;
        setAlignment(alignment);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const QString t = text();
        if (t.isEmpty()) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QFont f = font();
        f.setPixelSize(pixelSize_);
        f.setWeight(weight_);
        painter.setFont(f);
        painter.setPen(color_);
        painter.drawText(rect(), int(alignment()), t);
    }

private:
    QColor color_ = QColor(Qt::white);
    int pixelSize_ = 12;
    int weight_ = QFont::Normal;
};

/** 悬浮提示条（首次打开提示 / Tab 隐藏提示）。 */
class HintPill : public QWidget
{
public:
    explicit HintPill(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("ImageViewerHint"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
    }

    void setTokens(const ViewerTokens& tokens)
    {
        tokens_ = tokens;
        update();
    }

    void setMessage(const QString& text)
    {
        text_ = text;
        setAccessibleName(text);
        update();
    }

    QSize sizeHint() const override
    {
        QFont f = font();
        f.setPixelSize(12);
        f.setWeight(QFont::Normal);
        const QFontMetrics fm(f);
        return QSize(fm.horizontalAdvance(text_) + 28, 32);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = qMin(r.width(), r.height()) / 2.0;
        painter.setPen(Qt::NoPen);
        painter.setBrush(tokens_.overlayFill);
        painter.drawRoundedRect(r, radius, radius);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(tokens_.overlayBorder, 1.0));
        painter.drawRoundedRect(r, radius, radius);

        QFont f = font();
        f.setPixelSize(12);
        f.setWeight(QFont::Normal);
        painter.setFont(f);
        painter.setPen(tokens_.textSecondary);
        painter.drawText(rect(), Qt::AlignCenter, text_);
    }

private:
    ViewerTokens tokens_;
    QString text_;
};

/** 错误态 20px 警示线图标。 */
class ErrorGlyph : public QWidget
{
public:
    explicit ErrorGlyph(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("ImageViewerErrorIcon"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
    }

    void setTokens(const ViewerTokens& tokens)
    {
        tokens_ = tokens;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(2.5, 2.5, -2.5, -2.5);
        QPen pen(tokens_.textSecondary, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        QPainterPath path;
        path.moveTo(r.center().x(), r.top());
        path.lineTo(r.right(), r.bottom());
        path.lineTo(r.left(), r.bottom());
        path.closeSubpath();
        painter.drawPath(path);
        painter.drawLine(QPointF(r.center().x(), r.top() + r.height() * 0.36),
                         QPointF(r.center().x(), r.top() + r.height() * 0.64));
        painter.setPen(Qt::NoPen);
        painter.setBrush(tokens_.textSecondary);
        painter.drawEllipse(QPointF(r.center().x(), r.top() + r.height() * 0.78), 1.1, 1.1);
    }

private:
    ViewerTokens tokens_;
};

// ============================================================================
// ImageViewerDialog
// ============================================================================

ImageViewerDialog::ImageViewerDialog(const QImage& image, const QString& title, QWidget* parent)
    : QDialog(parent)
    , image_(image)
    , title_(title.isEmpty() ? QStringLiteral("图片查看") : title)
{
    setObjectName(QStringLiteral("ImageViewerDialog"));
    setWindowTitle(title_);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setWindowModality(Qt::NonModal);
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(title_);
    setAccessibleDescription(QStringLiteral("全屏图片查看器：按 Esc 关闭，滚轮缩放，拖动平移，Tab 隐藏控件"));

    if (image_.isNull() || image_.width() <= 0 || image_.height() <= 0) {
        hasError_ = true;
        errorReason_ = QStringLiteral("图片数据为空或已损坏");
    } else {
        QString reason;
        if (!isWithinSafeImageLimits(image_.size(), &reason)) {
            hasError_ = true;
            errorReason_ = reason.isEmpty() ? QStringLiteral("图片尺寸过大，超出安全上限") : reason;
        } else {
            // 既有语义：按图片原始像素 1:1 展示；仅在原图 DPR 非 1 时归一，避免常见 DPR=1 的隐式 detach。
            if (image_.devicePixelRatio() != 1.0) {
                image_.setDevicePixelRatio(1.0);
            }
            hasTransparency_ = imageHasTransparentPixels(image_);
        }
    }

    dark_ = detectDarkTheme();
    tokens_ = dark_ ? darkTokens() : lightTokens();

    returnFocus_ = QApplication::focusWidget();

    applyAppearance();
    setupUi();
    updateChromeState();
}

ImageViewerDialog::~ImageViewerDialog()
{
    cleanup();
}

bool ImageViewerDialog::isWithinSafeImageLimits(const QSize& size, QString* reason)
{
    if (!size.isValid() || size.width() <= 0 || size.height() <= 0) {
        if (reason) {
            *reason = QStringLiteral("图片数据为空或已损坏");
        }
        return false;
    }
    if (size.width() > kMaxSafeImageEdge || size.height() > kMaxSafeImageEdge) {
        if (reason) {
            *reason = QStringLiteral("图片尺寸过大，超出安全上限");
        }
        return false;
    }
    const qint64 pixels = qint64(size.width()) * qint64(size.height());
    if (pixels > kMaxSafeImagePixels) {
        if (reason) {
            *reason = QStringLiteral("图片尺寸过大，超出安全上限");
        }
        return false;
    }
    return true;
}

void ImageViewerDialog::applyAppearance()
{
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, tokens_.canvas);
    pal.setColor(QPalette::Base, tokens_.canvas);
    pal.setColor(QPalette::WindowText, tokens_.textPrimary);
    pal.setColor(QPalette::Text, tokens_.textPrimary);
    pal.setColor(QPalette::ButtonText, tokens_.textPrimary);
    setPalette(pal);
    setStyleSheet(QStringLiteral("QDialog#ImageViewerDialog { background: %1; }").arg(tokens_.canvas.name()));
    setAttribute(Qt::WA_OpaquePaintEvent, true);
}

void ImageViewerDialog::setupUi()
{
    auto* canvas = new ViewerCanvas(this);
    canvas_ = canvas;
    canvas->installEventFilter(this);

    errorGlyph_ = new ErrorGlyph(this);
    errorTitle_ = new ViewerLabel(this);
    errorTitle_->setObjectName(QStringLiteral("ImageViewerErrorTitle"));
    errorTitle_->setText(QStringLiteral("无法显示图片"));
    errorTitle_->setStyle(tokens_.textPrimary, 14, QFont::DemiBold);
    errorTitle_->setAccessibleName(QStringLiteral("无法显示图片"));
    errorMessage_ = new ViewerLabel(this);
    errorMessage_->setObjectName(QStringLiteral("ImageViewerErrorMessage"));
    errorMessage_->setText(errorReason_.isEmpty() ? QStringLiteral("图片数据为空或已损坏") : errorReason_);
    errorMessage_->setStyle(tokens_.textSecondary, 12, QFont::Normal);
    errorMessage_->setAccessibleName(errorMessage_->text());
    errorGlyph_->setTokens(tokens_);
    errorGlyph_->hide();
    errorTitle_->hide();
    errorMessage_->hide();

    overlayShadow_ = new OverlayShadow(this);
    overlayShadow_->setTokens(tokens_);
    overlayShadow_->hide();

    overlay_ = new CapsuleOverlay(this);
    overlay_->setTokens(tokens_);
    overlay_->installEventFilter(this);

    auto makeButton = [this](const QString& objectName) {
        auto* btn = new CapsuleButton(overlay_);
        btn->setObjectName(objectName);
        btn->setTokens(tokens_);
        btn->installEventFilter(this);
        return btn;
    };

    zoomOutBtn_ = makeButton(QStringLiteral("ImageViewerZoomOutButton"));
    zoomOutBtn_->setGlyph(CapsuleButton::Glyph::Minus);
    zoomOutBtn_->setIconMode(true);
    zoomOutBtn_->setToolTip(QStringLiteral("缩小 (−)"));
    zoomOutBtn_->setAccessibleName(QStringLiteral("缩小"));

    zoomLabel_ = new ViewerLabel(overlay_);
    zoomLabel_->setObjectName(QStringLiteral("ImageViewerZoomLabel"));
    zoomLabel_->setStyle(tokens_.textPrimary, 12, QFont::DemiBold);
    zoomLabel_->setToolTip(QStringLiteral("当前缩放比例"));
    zoomLabel_->setAccessibleName(QStringLiteral("缩放比例"));
    zoomLabel_->setText(QStringLiteral("100%"));
    zoomLabel_->installEventFilter(this);

    zoomInBtn_ = makeButton(QStringLiteral("ImageViewerZoomInButton"));
    zoomInBtn_->setGlyph(CapsuleButton::Glyph::Plus);
    zoomInBtn_->setIconMode(true);
    zoomInBtn_->setToolTip(QStringLiteral("放大 (+)"));
    zoomInBtn_->setAccessibleName(QStringLiteral("放大"));

    sepZoomMode_ = new CapsuleSeparator(overlay_);
    sepZoomMode_->setObjectName(QStringLiteral("ImageViewerZoomModeSeparator"));
    sepZoomMode_->setTokens(tokens_);
    sepZoomMode_->installEventFilter(this);

    fitBtn_ = makeButton(QStringLiteral("ImageViewerFitButton"));
    fitBtn_->setGlyph(CapsuleButton::Glyph::Fit);
    fitBtn_->setText(QStringLiteral("适应窗口"));
    fitBtn_->setCheckable(true);
    fitBtn_->setToolTip(QStringLiteral("适应窗口 (F / 0)"));
    fitBtn_->setAccessibleName(QStringLiteral("适应窗口"));

    actualBtn_ = makeButton(QStringLiteral("ImageViewerActualButton"));
    actualBtn_->setText(QStringLiteral("100%"));
    actualBtn_->setCheckable(true);
    actualBtn_->setToolTip(QStringLiteral("原始大小 100% (1 / Ctrl+0)"));
    actualBtn_->setAccessibleName(QStringLiteral("原始大小 100%"));

    sepModeInfo_ = new CapsuleSeparator(overlay_);
    sepModeInfo_->setObjectName(QStringLiteral("ImageViewerInfoSeparator"));
    sepModeInfo_->setTokens(tokens_);
    sepModeInfo_->installEventFilter(this);

    infoLabel_ = new ViewerLabel(overlay_);
    infoLabel_->setObjectName(QStringLiteral("ImageViewerInfo"));
    infoLabel_->setStyle(tokens_.textSecondary, 12, QFont::Normal);
    infoLabel_->setAccessibleName(QStringLiteral("图片信息"));
    infoLabel_->installEventFilter(this);

    sepInfoClose_ = new CapsuleSeparator(overlay_);
    sepInfoClose_->setObjectName(QStringLiteral("ImageViewerCloseSeparator"));
    sepInfoClose_->setTokens(tokens_);
    sepInfoClose_->installEventFilter(this);

    closeBtn_ = makeButton(QStringLiteral("ImageViewerCloseButton"));
    closeBtn_->setGlyph(CapsuleButton::Glyph::Close);
    closeBtn_->setIconMode(true);
    closeBtn_->setToolTip(QStringLiteral("关闭查看器 (Esc)"));
    closeBtn_->setAccessibleName(QStringLiteral("关闭查看器"));

    connect(zoomOutBtn_, &QPushButton::clicked, this, &ImageViewerDialog::zoomOut);
    connect(zoomInBtn_, &QPushButton::clicked, this, &ImageViewerDialog::zoomIn);
    connect(fitBtn_, &QPushButton::clicked, this, &ImageViewerDialog::fitToWindow);
    connect(actualBtn_, &QPushButton::clicked, this, &ImageViewerDialog::resetZoom);
    connect(closeBtn_, &QPushButton::clicked, this, [this]() { close(); });

    hint_ = new HintPill(this);
    hint_->setTokens(tokens_);
    hint_->setMessage(QStringLiteral("Esc 退出 · 滚轮缩放 · 拖动平移 · Tab 隐藏控件"));
    hint_->hide();

    overlayOpacity_ = new QGraphicsOpacityEffect(overlay_);
    overlayOpacity_->setOpacity(1.0);
    overlay_->setGraphicsEffect(overlayOpacity_);
    shadowOpacity_ = new QGraphicsOpacityEffect(overlayShadow_);
    shadowOpacity_->setOpacity(1.0);
    overlayShadow_->setGraphicsEffect(shadowOpacity_);
    hintOpacityEffect_ = new QGraphicsOpacityEffect(hint_);
    hintOpacityEffect_->setOpacity(0.0);
    hint_->setGraphicsEffect(hintOpacityEffect_);

    autoHideTimer_ = new QTimer(this);
    autoHideTimer_->setObjectName(QStringLiteral("ImageViewerAutoHideTimer"));
    autoHideTimer_->setSingleShot(true);
    autoHideTimer_->setInterval(kAutoHideDelayMs);
    connect(autoHideTimer_, &QTimer::timeout, this, &ImageViewerDialog::onAutoHideTimeout);

    cursorHideTimer_ = new QTimer(this);
    cursorHideTimer_->setObjectName(QStringLiteral("ImageViewerCursorHideTimer"));
    cursorHideTimer_->setSingleShot(true);
    connect(cursorHideTimer_, &QTimer::timeout, this, &ImageViewerDialog::onCursorHideTimeout);

    hintTimer_ = new QTimer(this);
    hintTimer_->setObjectName(QStringLiteral("ImageViewerHintTimer"));
    hintTimer_->setSingleShot(true);
    connect(hintTimer_, &QTimer::timeout, this, &ImageViewerDialog::onHintTimeout);

    wheelAnchorTimer_ = new QTimer(this);
    wheelAnchorTimer_->setObjectName(QStringLiteral("ImageViewerWheelAnchorTimer"));
    wheelAnchorTimer_->setSingleShot(true);
    connect(wheelAnchorTimer_, &QTimer::timeout, this, &ImageViewerDialog::resetWheelAnchor);

    chromeFadeAnim_ = new QVariantAnimation(this);
    chromeFadeAnim_->setDuration(0);
    connect(chromeFadeAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        setChromeOpacity(value.toReal());
    });
    connect(chromeFadeAnim_, &QAbstractAnimation::finished, this, [this]() {
        if (!overlay_ || !overlayShadow_) {
            return;
        }
        if (chromeTargetVisible_) {
            overlay_->show();
            overlayShadow_->show();
        } else {
            overlay_->hide();
            overlayShadow_->hide();
        }
    });

    hintFadeAnim_ = new QVariantAnimation(this);
    hintFadeAnim_->setDuration(0);
    connect(hintFadeAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        hintOpacity_ = qBound<qreal>(0.0, value.toReal(), 1.0);
        if (hintOpacityEffect_) {
            hintOpacityEffect_->setOpacity(hintOpacity_);
        }
    });
    connect(hintFadeAnim_, &QAbstractAnimation::finished, this, [this]() {
        if (!hint_) {
            return;
        }
        if (hintTargetVisible_) {
            hint_->show();
        } else {
            hint_->hide();
        }
    });

    zoomAnim_ = new QVariantAnimation(this);
    zoomAnim_->setDuration(kZoomAnimMs);
    zoomAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(zoomAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        const qreal t = qBound<qreal>(0.0, value.toReal(), 1.0);
        const qreal logZ0 = std::log(qMax<qreal>(1e-9, animZ0_));
        const qreal logZ1 = std::log(qMax<qreal>(1e-9, animZ1_));
        const qreal z = std::exp(logZ0 + (logZ1 - logZ0) * t);
        zoom_ = z;
        if (animAnchored_) {
            offset_ = clampOffsetFor(animAnchorView_ - animAnchorImage_ * z, z, viewportSize(), imageSizeF());
        } else {
            offset_ = animOrigin0_ + (animOrigin1_ - animOrigin0_) * t;
        }
        updateZoomReadout();
    });
    connect(zoomAnim_, &QAbstractAnimation::finished, this, [this]() {
        zoom_ = animZ1_;
        offset_ = animOrigin1_;
        updateChromeState();
        updateCursor();
        if (canvas_) {
            canvas_->update();
        }
    });
}

bool ImageViewerDialog::hasValidImage() const
{
    return !image_.isNull() && image_.width() > 0 && image_.height() > 0 && !hasError_;
}

QImage ImageViewerDialog::image() const
{
    return image_;
}

bool ImageViewerDialog::isChromeVisible() const
{
    return overlay_ != nullptr && overlay_->isVisible();
}

QSizeF ImageViewerDialog::imageSizeF() const
{
    return QSizeF(qMax(1, image_.width()), qMax(1, image_.height()));
}

QSizeF ImageViewerDialog::viewportSize() const
{
    if (canvas_ != nullptr && canvas_->width() > 0 && canvas_->height() > 0) {
        return QSizeF(canvas_->width(), canvas_->height());
    }
    return QSizeF(qMax(1, width()), qMax(1, height()));
}

QPointF ImageViewerDialog::viewportCenter() const
{
    const QSizeF v = viewportSize();
    return QPointF(v.width() / 2.0, v.height() / 2.0);
}

QRectF ImageViewerDialog::stageRect() const
{
    const QSizeF v = viewportSize();
    const qreal w = v.width();
    const qreal h = v.height();
    const bool compact = (w < 640.0 || h < 480.0);
    const qreal pad = compact ? 16.0 : 32.0;
    const qreal bottomPad = (h < 480.0 ? kCapsuleBottomOffsetCompact : kCapsuleBottomOffsetNormal)
        + qreal(kCapsuleHeight) + qreal(kCapsuleGap);
    return QRectF(pad, pad, qMax(1.0, w - 2.0 * pad), qMax(1.0, h - pad - bottomPad));
}

qreal ImageViewerDialog::fitScale() const
{
    if (!hasValidImage()) {
        return 1.0;
    }
    const QRectF stage = stageRect();
    const qreal sx = stage.width() / qreal(image_.width());
    const qreal sy = stage.height() / qreal(image_.height());
    return qMin<qreal>(1.0, qMin(sx, sy));
}

qreal ImageViewerDialog::minZoomValue() const
{
    if (!hasValidImage()) {
        return 0.05;
    }
    return qMin<qreal>(0.05, fitScale());
}

qreal ImageViewerDialog::clampZoomValue(qreal zoom) const
{
    if (!std::isfinite(zoom) || zoom <= 0.0) {
        return qBound<qreal>(0.05, 1.0, 16.0);
    }
    return qBound<qreal>(minZoomValue(), zoom, 16.0);
}

QPointF ImageViewerDialog::fitOffset(qreal fit) const
{
    const QPointF stageCenter = stageRect().center();
    const QSizeF img = imageSizeF();
    return stageCenter - QPointF(img.width() * fit / 2.0, img.height() * fit / 2.0);
}

QPointF ImageViewerDialog::centeredOffsetFor(qreal zoom) const
{
    const QSizeF v = viewportSize();
    const QSizeF img = imageSizeF();
    return QPointF((v.width() - img.width() * zoom) / 2.0, (v.height() - img.height() * zoom) / 2.0);
}

QPointF ImageViewerDialog::clampOffsetFor(const QPointF& offset, qreal zoom, const QSizeF& view, const QSizeF& img) const
{
    const qreal sw = img.width() * zoom;
    const qreal sh = img.height() * zoom;
    QPointF o = offset;
    if (sw <= view.width()) {
        o.setX((view.width() - sw) / 2.0);
    } else {
        o.setX(qBound(view.width() - sw, o.x(), 0.0));
    }
    if (sh <= view.height()) {
        o.setY((view.height() - sh) / 2.0);
    } else {
        o.setY(qBound(view.height() - sh, o.y(), 0.0));
    }
    return o;
}

void ImageViewerDialog::clampOffset()
{
    if (!hasValidImage()) {
        return;
    }
    offset_ = clampOffsetFor(offset_, zoom_, viewportSize(), imageSizeF());
}

QRectF ImageViewerDialog::computedImageRect(bool snapActual) const
{
    if (!hasValidImage()) {
        return QRectF();
    }
    QPointF off = offset_;
    qreal w = image_.width() * zoom_;
    qreal h = image_.height() * zoom_;
    if (snapActual && isNearActualSize()) {
        off = QPointF(qRound(off.x()), qRound(off.y()));
        w = image_.width();
        h = image_.height();
    }
    return QRectF(off, QSizeF(w, h));
}

QRectF ImageViewerDialog::imageRect() const
{
    return computedImageRect(true);
}

QPointF ImageViewerDialog::imagePointAt(const QPointF& viewportPoint) const
{
    if (!hasValidImage() || zoom_ <= 0.0) {
        return QPointF();
    }
    return (viewportPoint - offset_) / zoom_;
}

bool ImageViewerDialog::isNearActualSize() const
{
    return qAbs(zoom_ - 1.0) <= 0.005;
}

bool ImageViewerDialog::canPan() const
{
    if (!hasValidImage() || fitMode_) {
        return false;
    }
    const QSizeF v = viewportSize();
    return image_.width() * zoom_ > v.width() + 0.5 || image_.height() * zoom_ > v.height() + 0.5;
}

QString ImageViewerDialog::formatZoomPercent(qreal zoom) const
{
    const qreal pct = zoom * 100.0;
    if (!std::isfinite(pct) || pct < 1.0) {
        return QStringLiteral("<1%");
    }
    return QStringLiteral("%1%").arg(qRound(pct));
}

QString ImageViewerDialog::infoText() const
{
    if (!hasValidImage()) {
        return QString();
    }
    return QStringLiteral("%1 × %2 px").arg(image_.width()).arg(image_.height());
}

bool ImageViewerDialog::detectDarkTheme() const
{
    for (QWidget* w = parentWidget(); w != nullptr; w = w->parentWidget()) {
        if (auto* tab = qobject_cast<DocumentTab*>(w)) {
            return tab->theme().dark;
        }
    }
    if (QWidget* p = parentWidget()) {
        const QPalette pal = p->palette();
        if (pal.color(QPalette::Window).lightness() < 100 || pal.color(QPalette::Base).lightness() < 100) {
            return true;
        }
    }
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        const QPalette pal = app->palette();
        if (pal.color(QPalette::Window).lightness() < 100) {
            return true;
        }
        const QString qss = app->styleSheet();
        static const QRegularExpression re(
            QStringLiteral("QMainWindow\\s*,\\s*QDialog\\s*\\{\\s*background\\s*:\\s*(#[0-9a-fA-F]{6})"));
        const QRegularExpressionMatch match = re.match(qss);
        if (match.hasMatch()) {
            const QColor c(match.captured(1));
            if (c.isValid() && c.lightness() < 100) {
                return true;
            }
        }
    }
    return false;
}

bool ImageViewerDialog::reduceMotion() const
{
    const QString value = qEnvironmentVariable("QINGMO_REDUCE_MOTION").trimmed();
    if (value.isEmpty() || value == QStringLiteral("0")) {
        return false;
    }
    return value.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0;
}

void ImageViewerDialog::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), tokens_.canvas);
}

void ImageViewerDialog::paintCanvas(QPainter& painter, const QRect& rect)
{
    painter.save();
    painter.fillRect(rect, tokens_.canvas);
    if (!hasValidImage()) {
        painter.restore();
        return;
    }

    const QRectF target = computedImageRect(true);
    const QRectF viewRect(0.0, 0.0, rect.width(), rect.height());
    const QRectF visible = target.intersected(viewRect);
    if (visible.isEmpty()) {
        painter.restore();
        return;
    }

    if (!hasTransparency_) {
        painter.setRenderHint(QPainter::Antialiasing, true);
        drawImageShadow(painter, target);
    }
    if (hasTransparency_) {
        drawCheckerboard(painter, target, visible);
    }

    // 只绘制可见区域对应的源矩形，降低大图缩放重绘成本。
    const qreal scaleX = target.width() / qreal(image_.width());
    const qreal scaleY = target.height() / qreal(image_.height());
    const QRectF src((visible.left() - target.left()) / scaleX,
                     (visible.top() - target.top()) / scaleY,
                     visible.width() / scaleX,
                     visible.height() / scaleY);
    painter.save();
    painter.setClipRect(visible);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !isNearActualSize());
    painter.drawImage(visible, image_, src);
    painter.restore();

    // 图片外描边 1px（屏幕空间，不随缩放变粗）。
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(Qt::NoPen);
    painter.setBrush(tokens_.imageOutline);
    const qreal l = target.left();
    const qreal t = target.top();
    const qreal r = target.right();
    const qreal b = target.bottom();
    painter.drawRect(QRectF(l - 1.0, t - 1.0, (r - l) + 2.0, 1.0));
    painter.drawRect(QRectF(l - 1.0, b, (r - l) + 2.0, 1.0));
    painter.drawRect(QRectF(l - 1.0, t, 1.0, b - t));
    painter.drawRect(QRectF(r, t, 1.0, b - t));
    painter.restore();
    painter.restore();
}

void ImageViewerDialog::drawImageShadow(QPainter& painter, const QRectF& target)
{
    const qreal totalAlpha = tokens_.imageShadow.alphaF();
    if (totalAlpha <= 0.0) {
        return;
    }
    const int layers = 20;
    const qreal spread = dark_ ? 32.0 : 24.0;
    const qreal offsetY = dark_ ? 12.0 : 8.0;
    const qreal perLayer = 1.0 - std::pow(qMax(0.0, 1.0 - totalAlpha), 1.0 / layers);
    QColor color = tokens_.imageShadow;
    color.setAlphaF(perLayer);

    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    for (int i = layers - 1; i >= 0; --i) {
        const qreal grow = spread * qreal(i) / qreal(layers - 1);
        const QRectF r = target.adjusted(-grow, -grow + offsetY, grow, grow + offsetY);
        if (r.width() <= 1.0 || r.height() <= 1.0) {
            continue;
        }
        const qreal radius = qMin(16.0 + grow * 0.5, qMin(r.width(), r.height()) / 2.0);
        painter.drawRoundedRect(r, radius, radius);
    }
    painter.restore();
}

void ImageViewerDialog::drawCheckerboard(QPainter& painter, const QRectF& target, const QRectF& visible)
{
    painter.save();
    painter.setClipRect(visible);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(visible, tokens_.checkerB);
    const qreal cell = 10.0;
    const int startCol = qFloor((visible.left() - target.left()) / cell);
    const int endCol = qCeil((visible.right() - target.left()) / cell);
    const int startRow = qFloor((visible.top() - target.top()) / cell);
    const int endRow = qCeil((visible.bottom() - target.top()) / cell);
    painter.setPen(Qt::NoPen);
    painter.setBrush(tokens_.checkerA);
    for (int row = startRow; row < endRow; ++row) {
        for (int col = startCol; col < endCol; ++col) {
            if (((row + col) & 1) == 0) {
                painter.drawRect(QRectF(target.left() + col * cell, target.top() + row * cell, cell, cell));
            }
        }
    }
    painter.restore();
}

void ImageViewerDialog::updateZoomReadout()
{
    if (zoomLabel_ != nullptr) {
        zoomLabel_->setText(formatZoomPercent(zoom_));
        zoomLabel_->setAccessibleName(QStringLiteral("缩放比例：%1").arg(zoomLabel_->text()));
        zoomLabel_->update();
    }
    if (fitBtn_ != nullptr) {
        fitBtn_->setChecked(hasValidImage() && fitMode_);
        fitBtn_->update();
    }
    if (actualBtn_ != nullptr) {
        actualBtn_->setChecked(hasValidImage() && !fitMode_ && isNearActualSize());
        actualBtn_->update();
    }
    if (canvas_ != nullptr) {
        canvas_->update();
    }
}

void ImageViewerDialog::updateChromeState()
{
    if (overlay_ == nullptr) {
        return;
    }
    const bool valid = hasValidImage();
    if (zoomOutBtn_ != nullptr) {
        zoomOutBtn_->setEnabled(valid);
    }
    if (zoomInBtn_ != nullptr) {
        zoomInBtn_->setEnabled(valid);
    }
    if (fitBtn_ != nullptr) {
        fitBtn_->setEnabled(valid);
    }
    if (actualBtn_ != nullptr) {
        actualBtn_->setEnabled(valid);
    }
    if (closeBtn_ != nullptr) {
        closeBtn_->setEnabled(true);
    }

    updateZoomReadout();

    if (infoLabel_ != nullptr) {
        const QString info = infoText();
        infoLabel_->setText(info);
        infoLabel_->setToolTip(info.isEmpty() ? title_ : QStringLiteral("%1 · %2").arg(title_, info));
        infoLabel_->setAccessibleName(info.isEmpty() ? QStringLiteral("图片信息") : QStringLiteral("图片信息：%1").arg(info));
        infoLabel_->update();
    }
    if (canvas_ != nullptr) {
        canvas_->setAccessibleName(QStringLiteral("图片查看：%1").arg(title_));
        if (valid) {
            canvas_->setAccessibleDescription(
                QStringLiteral("尺寸 %1 × %2 像素，当前缩放 %3，按 Esc 关闭，滚轮缩放，拖动平移")
                    .arg(image_.width())
                    .arg(image_.height())
                    .arg(formatZoomPercent(zoom_)));
        } else {
            canvas_->setAccessibleDescription(errorReason_.isEmpty() ? QStringLiteral("图片无法显示")
                                                                     : errorReason_);
        }
    }
    updateMenuState();
    layoutChrome();
    layoutErrorUi();
    if (hint_ != nullptr && hint_->isVisible()) {
        layoutHint();
    }
}

void ImageViewerDialog::updateCursor()
{
    if (canvas_ == nullptr) {
        return;
    }
    Qt::CursorShape shape = Qt::ArrowCursor;
    if (!hasValidImage()) {
        shape = Qt::ArrowCursor;
    } else if (dragging_) {
        shape = Qt::ClosedHandCursor;
    } else if (cursorHidden_) {
        shape = Qt::BlankCursor;
    } else if (canPan()) {
        shape = Qt::OpenHandCursor;
    } else {
        shape = Qt::ArrowCursor;
    }
    canvas_->setCursor(QCursor(shape));
}

void ImageViewerDialog::layoutChrome()
{
    if (overlay_ == nullptr || overlayShadow_ == nullptr) {
        return;
    }
    const int W = qMax(1, width());
    const int H = qMax(1, height());
    const bool valid = hasValidImage();
    const bool compactH = H < 480;
    const int bottomOffset = compactH ? kCapsuleBottomOffsetCompact : kCapsuleBottomOffsetNormal;
    const bool narrow640 = W < 640;
    const bool narrow480 = W < 480;
    const bool narrow360 = W < 360;

    const int iconBtn = narrow360 ? 32 : 36;
    const int marginH = narrow360 ? 4 : 8;
    const int textPadH = narrow360 ? 8 : 10;
    const int zoomW = narrow360 ? 42 : 46;
    const int labelH = 32;

    const bool showZoomLabel = valid && infoVisible_;
    const bool showInfo = valid && infoVisible_ && !narrow640;
    const bool showSepZoomMode = !narrow360;
    const bool showSepModeInfo = !narrow360 && showInfo;
    const bool showSepInfoClose = !narrow360;

    zoomOutBtn_->setVisible(true);
    zoomInBtn_->setVisible(true);
    fitBtn_->setVisible(true);
    actualBtn_->setVisible(true);
    closeBtn_->setVisible(true);
    zoomLabel_->setVisible(showZoomLabel);
    infoLabel_->setVisible(showInfo);
    sepZoomMode_->setVisible(showSepZoomMode);
    sepModeInfo_->setVisible(showSepModeInfo);
    sepInfoClose_->setVisible(showSepInfoClose);

    zoomOutBtn_->setIconMode(true);
    zoomInBtn_->setIconMode(true);
    closeBtn_->setIconMode(true);
    zoomOutBtn_->setCompact(narrow360);
    zoomInBtn_->setCompact(narrow360);
    closeBtn_->setCompact(narrow360);
    fitBtn_->setIconMode(narrow480);
    fitBtn_->setCompact(narrow360);
    actualBtn_->setIconMode(false);
    actualBtn_->setCompact(narrow360);

    zoomOutBtn_->setFixedSize(iconBtn, iconBtn);
    zoomInBtn_->setFixedSize(iconBtn, iconBtn);
    closeBtn_->setFixedSize(iconBtn, iconBtn);

    const QFont baseFont = font();
    if (narrow480) {
        fitBtn_->setFixedSize(iconBtn, iconBtn);
    } else {
        const int fitTextW = measureTextWidth(baseFont, fitBtn_->text(), 12, QFont::Medium) + 2 * textPadH;
        fitBtn_->setFixedSize(qMax(48, fitTextW), 32);
    }
    const int actualTextW = measureTextWidth(baseFont, actualBtn_->text(), 12, QFont::Medium) + 2 * textPadH;
    actualBtn_->setFixedSize(qMax(48, actualTextW), 32);
    zoomLabel_->setFixedSize(zoomW, labelH);
    const int infoW = infoLabel_->text().isEmpty()
        ? 0
        : measureTextWidth(baseFont, infoLabel_->text(), 12, QFont::Normal) + 12;
    if (showInfo) {
        infoLabel_->setFixedSize(qMax(24, infoW), labelH);
    }
    sepZoomMode_->setFixedSize(1, 20);
    sepModeInfo_->setFixedSize(1, 20);
    sepInfoClose_->setFixedSize(1, 20);

    struct Item {
        QWidget* widget = nullptr;
        int width = 0;
        int height = 0;
        bool separator = false;
    };
    QVector<Item> items;
    auto add = [&items](QWidget* w, int sw, int sh, bool sep) {
        if (w != nullptr && !w->isHidden()) {
            items.append(Item{w, sw, sh, sep});
        }
    };
    add(zoomOutBtn_, iconBtn, iconBtn, false);
    add(zoomLabel_, zoomW, labelH, false);
    add(zoomInBtn_, iconBtn, iconBtn, false);
    add(sepZoomMode_, 1, 20, true);
    add(fitBtn_, fitBtn_->width(), 32, false);
    add(actualBtn_, actualBtn_->width(), 32, false);
    add(sepModeInfo_, 1, 20, true);
    add(infoLabel_, showInfo ? infoLabel_->width() : 0, labelH, false);
    add(sepInfoClose_, 1, 20, true);
    add(closeBtn_, iconBtn, iconBtn, false);

    int contentW = marginH;
    for (int i = 0; i < items.size(); ++i) {
        if (i > 0) {
            contentW += (items.at(i).separator || items.at(i - 1).separator) ? 6 : 2;
        }
        contentW += items.at(i).width;
    }
    contentW += marginH;
    const int overlayW = qMin(contentW, qMax(1, W - 48));
    const int overlayH = kCapsuleHeight;
    const int overlayX = (W - overlayW) / 2;
    const int overlayY = H - bottomOffset - overlayH;
    overlay_->setGeometry(overlayX, overlayY, overlayW, overlayH);

    int x = marginH;
    QWidget* prev = nullptr;
    QVector<Item> placed;
    for (const Item& item : items) {
        if (prev != nullptr) {
            x += (item.separator || (!placed.isEmpty() && placed.last().separator)) ? 6 : 2;
        }
        const int y = (overlayH - item.height) / 2;
        item.widget->setGeometry(x, y, item.width, item.height);
        x += item.width;
        prev = item.widget;
        placed.append(item);
    }

    overlayShadow_->setGeometry(overlayX - kShadowPad,
                                overlayY - kShadowPad,
                                overlayW + 2 * kShadowPad,
                                overlayH + 2 * kShadowPad + 8);
    overlayShadow_->raise();
    overlay_->raise();
    if (hint_ != nullptr && hint_->isVisible()) {
        hint_->raise();
    }
}

void ImageViewerDialog::layoutErrorUi()
{
    if (errorGlyph_ == nullptr || errorTitle_ == nullptr || errorMessage_ == nullptr) {
        return;
    }
    const bool show = hasError_;
    errorGlyph_->setVisible(show);
    errorTitle_->setVisible(show);
    errorMessage_->setVisible(show);
    if (!show) {
        return;
    }
    const int W = qMax(1, width());
    const int H = qMax(1, height());
    const QFont baseFont = font();
    const int tw = measureTextWidth(baseFont, errorTitle_->text(), 14, QFont::DemiBold);
    const int mw = measureTextWidth(baseFont, errorMessage_->text(), 12, QFont::Normal);
    const int iconSize = 20;
    const int gap1 = 12;
    const int titleH = 22;
    const int gap2 = 4;
    const int msgH = 18;
    const int totalH = iconSize + gap1 + titleH + gap2 + msgH;
    const int top = qMax(16, (H - totalH) / 2);
    const int maxTextW = qMax(40, W - 32);
    const int titleW = qMin(maxTextW, tw + 24);
    const int msgW = qMin(maxTextW, mw + 24);
    errorGlyph_->setGeometry((W - iconSize) / 2, top, iconSize, iconSize);
    errorTitle_->setGeometry((W - titleW) / 2, top + iconSize + gap1, titleW, titleH);
    errorMessage_->setGeometry((W - msgW) / 2, top + iconSize + gap1 + titleH + gap2, msgW, msgH);
    errorGlyph_->raise();
    errorTitle_->raise();
    errorMessage_->raise();
}

void ImageViewerDialog::layoutHint()
{
    if (hint_ == nullptr) {
        return;
    }
    const int W = qMax(1, width());
    const int H = qMax(1, height());
    const int bottomOffset = (H < 480) ? kCapsuleBottomOffsetCompact : kCapsuleBottomOffsetNormal;
    const QSize hintSize = hint_->sizeHint();
    const int maxW = qMax(80, W - 48);
    const int hw = qMin(qMax(80, hintSize.width()), maxW);
    const int hh = 32;
    const int hx = (W - hw) / 2;
    int hy = H - bottomOffset - hh;
    if (!hintIsTabToast_ && overlay_ != nullptr && overlay_->isVisible()) {
        hy = overlay_->y() - 10 - hh;
    }
    hint_->setGeometry(hx, qMax(8, hy), hw, hh);
}

void ImageViewerDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    if (canvas_ == nullptr) {
        return;
    }
    canvas_->setGeometry(rect());
    layoutChrome();
    layoutErrorUi();
    if (hasValidImage()) {
        if (fitMode_) {
            applyFitNow();
        } else {
            clampOffset();
            updateZoomReadout();
        }
    }

    if (!shownOnce_) {
        shownOnce_ = true;
        if (returnFocus_.isNull()) {
            returnFocus_ = QApplication::focusWidget();
        }
        chromeTargetVisible_ = true;
        setChromeOpacity(1.0);
        if (overlay_ != nullptr) {
            overlay_->show();
        }
        if (overlayShadow_ != nullptr) {
            overlayShadow_->show();
        }
        if (hasError_) {
            autoHideTimer_->stop();
            cursorHideTimer_->stop();
            hideHint(true);
            layoutErrorUi();
        } else {
            initialHintDismissed_ = false;
            showInitialHint();
            scheduleAutoHide(kAutoHideDelayMs);
            scheduleCursorHide(kCursorIdleNormalMs);
        }
        updateChromeState();
        updateCursor();
        if (canvas_ != nullptr) {
            canvas_->update();
        }
    }
    setFocus(Qt::ActiveWindowFocusReason);
}

void ImageViewerDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    if (canvas_ == nullptr) {
        return;
    }
    const QSize oldCanvas = canvas_->size();
    canvas_->setGeometry(rect());
    if (!oldCanvas.isEmpty() && oldCanvas != size() && hasValidImage() && !fitMode_) {
        offset_ += QPointF((width() - oldCanvas.width()) / 2.0, (height() - oldCanvas.height()) / 2.0);
        clampOffset();
    }
    layoutChrome();
    layoutErrorUi();
    layoutHint();
    if (hasValidImage()) {
        if (fitMode_) {
            applyFitNow();
        } else {
            clampOffset();
            updateZoomReadout();
        }
    }
    if (canvas_ != nullptr) {
        canvas_->update();
    }
}

void ImageViewerDialog::closeEvent(QCloseEvent* event)
{
    if (closing_) {
        event->accept();
        return;
    }
    closing_ = true;
    cleanup();
    if (canvas_ != nullptr) {
        canvas_->setCursor(QCursor(Qt::ArrowCursor));
    }
    QWidget::closeEvent(event);
    restoreFocusLater();
    event->accept();
}

void ImageViewerDialog::contextMenuEvent(QContextMenuEvent* event)
{
    showContextMenuAt(event->globalPos());
    event->accept();
}

bool ImageViewerDialog::focusNextPrevChild(bool next)
{
    Q_UNUSED(next);
    return false;
}

void ImageViewerDialog::accept()
{
    close();
}

void ImageViewerDialog::reject()
{
    close();
}

void ImageViewerDialog::done(int result)
{
    Q_UNUSED(result);
    close();
}

void ImageViewerDialog::cleanup()
{
    if (cleaned_) {
        return;
    }
    cleaned_ = true;
    closing_ = true;
    if (autoHideTimer_ != nullptr) {
        autoHideTimer_->stop();
    }
    if (cursorHideTimer_ != nullptr) {
        cursorHideTimer_->stop();
    }
    if (hintTimer_ != nullptr) {
        hintTimer_->stop();
    }
    if (wheelAnchorTimer_ != nullptr) {
        wheelAnchorTimer_->stop();
    }
    if (chromeFadeAnim_ != nullptr) {
        chromeFadeAnim_->stop();
    }
    if (hintFadeAnim_ != nullptr) {
        hintFadeAnim_->stop();
    }
    if (zoomAnim_ != nullptr) {
        zoomAnim_->stop();
    }
    if (menu_ != nullptr && menu_->isVisible()) {
        menu_->close();
    }
    cursorHidden_ = false;
    if (canvas_ != nullptr) {
        canvas_->setCursor(QCursor(Qt::ArrowCursor));
    }
    disconnectScreenSignals();
    if (windowScreenConnection_) {
        QObject::disconnect(windowScreenConnection_);
        windowScreenConnection_ = QMetaObject::Connection();
    }
}

QWidget* ImageViewerDialog::resolveFocusTarget() const
{
    if (returnFocus_ != nullptr && returnFocus_->isVisible() && returnFocus_->isEnabled()) {
        return returnFocus_.data();
    }
    QWidget* host = parentWidget();
    if (auto* tab = qobject_cast<DocumentTab*>(host)) {
        if (tab->editor() != nullptr && tab->editor()->isVisible()) {
            return tab->editor();
        }
        if (tab->currentPreviewBackend() == DocumentTab::PreviewBackend::HighFidelity
            && tab->highFidelityPreviewWidget() != nullptr
            && tab->highFidelityPreviewWidget()->isVisible()) {
            return tab->highFidelityPreviewWidget();
        }
        if (tab->preview() != nullptr && tab->preview()->isVisible()) {
            return tab->preview();
        }
    }
    if (host != nullptr && host->isVisible()) {
        return host;
    }
    return returnFocus_.data();
}

void ImageViewerDialog::restoreFocusLater()
{
    if (suppressFocusRestore_) {
        return;
    }
    QPointer<QWidget> host = parentWidget();
    if (host != nullptr) {
        const QList<ImageViewerDialog*> siblings = host->findChildren<ImageViewerDialog*>();
        for (ImageViewerDialog* v : siblings) {
            if (v != nullptr && v != this && v->isVisible()) {
                return;
            }
        }
    }
    QWidget* target = resolveFocusTarget();
    emit focusReturnRequested(target);
    if (target == nullptr || !target->isVisible()) {
        return;
    }
    const QPointer<QWidget> targetPtr(target);
    QTimer::singleShot(0, qApp, [targetPtr]() {
        if (targetPtr == nullptr) {
            return;
        }
        targetPtr->setFocus(Qt::ActiveWindowFocusReason);
        if (QWidget* w = targetPtr->window()) {
            w->activateWindow();
        }
    });
}

// ============================================================================
// 打开 / 多屏
// ============================================================================

QScreen* ImageViewerDialog::pickTargetScreen() const
{
    QWidget* host = parentWidget() != nullptr ? parentWidget()->window() : nullptr;
    QScreen* target = nullptr;
    if (host != nullptr) {
        const QRect frame = host->frameGeometry();
        const QPoint cursorPos = QCursor::pos();
        if (frame.contains(cursorPos)) {
            target = QGuiApplication::screenAt(cursorPos);
        }
        if (target == nullptr) {
            target = QGuiApplication::screenAt(frame.center());
        }
        if (target == nullptr) {
            target = host->screen();
        }
    } else {
        target = QGuiApplication::screenAt(QCursor::pos());
    }
    if (target == nullptr) {
        target = QGuiApplication::screenAt(QCursor::pos());
    }
    if (target == nullptr) {
        target = QGuiApplication::primaryScreen();
    }
    return target;
}

void ImageViewerDialog::disconnectScreenSignals()
{
    for (const QMetaObject::Connection& c : screenConnections_) {
        QObject::disconnect(c);
    }
    screenConnections_.clear();
    if (screenRemovedConnected_ && screenRemovedConnection_) {
        QObject::disconnect(screenRemovedConnection_);
    }
    screenRemovedConnection_ = QMetaObject::Connection();
    screenRemovedConnected_ = false;
}

void ImageViewerDialog::connectTargetScreen(QScreen* screen)
{
    disconnectScreenSignals();
    targetScreen_ = screen;
    if (screen != nullptr) {
        screenConnections_.append(connect(screen, &QScreen::geometryChanged, this,
                                          &ImageViewerDialog::onScreenGeometryChanged));
    }
    if (qApp != nullptr) {
        screenRemovedConnection_ = connect(qApp, &QGuiApplication::screenRemoved, this,
                                           &ImageViewerDialog::onScreenRemoved);
        screenRemovedConnected_ = true;
    }
}

void ImageViewerDialog::onScreenGeometryChanged()
{
    if (closing_) {
        return;
    }
    layoutChrome();
    layoutErrorUi();
    layoutHint();
    if (hasValidImage()) {
        if (fitMode_) {
            applyFitNow();
        } else {
            clampOffset();
            updateZoomReadout();
        }
    }
    if (canvas_ != nullptr) {
        canvas_->update();
    }
}

void ImageViewerDialog::onScreenRemoved(QScreen* screen)
{
    if (closing_ || screen == nullptr || screen != targetScreen_.data()) {
        return;
    }
    const QList<QScreen*> remaining = QGuiApplication::screens();
    if (remaining.isEmpty()) {
        close();
        return;
    }
    QScreen* fallback = QGuiApplication::primaryScreen();
    if (fallback == nullptr || !remaining.contains(fallback)) {
        fallback = remaining.first();
    }
    connectTargetScreen(fallback);
    const QString platform = QGuiApplication::platformName();
    const bool wayland = platform.contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
    if (fallback != nullptr) {
        if (!wayland) {
            winId();
            if (QWindow* wh = windowHandle()) {
                if (wh->screen() != fallback) {
                    wh->setScreen(fallback);
                }
            }
            setGeometry(fallback->geometry());
        }
        if (isVisible()) {
            showFullScreen();
        }
    }
    onScreenGeometryChanged();
}

void ImageViewerDialog::onWindowScreenChanged(QScreen* screen)
{
    if (closing_ || screen == nullptr || screen == targetScreen_.data()) {
        return;
    }
    connectTargetScreen(screen);
    onScreenGeometryChanged();
}

void ImageViewerDialog::showImmersive()
{
    if (closing_) {
        return;
    }
    if (returnFocus_.isNull()) {
        returnFocus_ = QApplication::focusWidget();
    }

    // 单实例：同一父控件下只允许一个查看器，旧实例抑制焦点归还后关闭。
    if (QWidget* host = parentWidget()) {
        const QList<ImageViewerDialog*> siblings =
            host->findChildren<ImageViewerDialog*>(QString(), Qt::FindDirectChildrenOnly);
        for (ImageViewerDialog* other : siblings) {
            if (other != nullptr && other != this) {
                other->suppressFocusRestore_ = true;
                other->close();
            }
        }
    }

    QScreen* target = pickTargetScreen();
    connectTargetScreen(target);

    const QString platform = QGuiApplication::platformName();
    const bool wayland = platform.contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
    // 先创建原生窗口句柄，再在 Qt 5.15 已提供的 QWindow 上尝试指定目标屏。
    winId();
    QWindow* window = windowHandle();
    if (window != nullptr) {
        if (target != nullptr && window->screen() != target) {
            window->setScreen(target);
        }
        if (!windowScreenConnection_) {
            windowScreenConnection_ = connect(window, &QWindow::screenChanged, this,
                                              &ImageViewerDialog::onWindowScreenChanged);
        }
    }
    if (target != nullptr && !wayland) {
        // 非 Wayland 先落到目标屏几何再全屏；不直接 move(0,0)，避免多屏坐标错乱。
        setGeometry(target->geometry());
    }
    // Wayland：Qt 5.15.2 的 xdg-shell set_fullscreen 缺少 output 参数（5.15.3 才修复），
    // 由合成器决定所在输出；不做 move/setGeometry 以免窗口跳位。

    showFullScreen();
    raise();
    activateWindow();
    setFocus(Qt::ActiveWindowFocusReason);
}

// ============================================================================
// 缩放 / 平移 / 动画
// ============================================================================

void ImageViewerDialog::applyFitNow()
{
    if (!hasValidImage()) {
        return;
    }
    fitMode_ = true;
    zoom_ = fitScale();
    offset_ = fitOffset(zoom_);
    updateZoomReadout();
}

void ImageViewerDialog::stopZoomAnimation()
{
    if (zoomAnim_ != nullptr && zoomAnim_->state() == QAbstractAnimation::Running) {
        zoomAnim_->stop();
    }
}

void ImageViewerDialog::startZoomAnimation(qreal targetZoom, const QPointF& targetOffset, bool endsFit,
                                           bool useAnchor, const QPointF& anchorView, const QPointF& anchorImage)
{
    if (!hasValidImage()) {
        return;
    }
    stopZoomAnimation();
    resetWheelAnchor();
    fitMode_ = endsFit;

    const bool instant = reduceMotion() || !isVisible()
        || (qAbs(zoom_ - targetZoom) < 1e-9 && (offset_ - targetOffset).manhattanLength() < 0.01);
    if (instant) {
        zoom_ = targetZoom;
        offset_ = targetOffset;
        updateChromeState();
        updateCursor();
        return;
    }

    animZ0_ = zoom_;
    animZ1_ = targetZoom;
    animOrigin0_ = offset_;
    animOrigin1_ = targetOffset;
    animAnchored_ = useAnchor;
    animAnchorView_ = anchorView;
    animAnchorImage_ = anchorImage;
    zoomAnim_->setDuration(kZoomAnimMs);
    zoomAnim_->setEasingCurve(QEasingCurve::OutCubic);
    zoomAnim_->setStartValue(0.0);
    zoomAnim_->setEndValue(1.0);
    zoomAnim_->start();
    updateZoomReadout();
    updateCursor();
}

void ImageViewerDialog::zoomIn()
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    resetWheelAnchor();
    const qreal target = clampZoomValue(zoom_ * 1.25);
    if (qAbs(target - zoom_) < 1e-9) {
        revealChromeInternal(true);
        return;
    }
    const QPointF anchor = viewportCenter();
    const QPointF imgPt = (anchor - offset_) / zoom_;
    const QPointF targetOffset = clampOffsetFor(anchor - imgPt * target, target, viewportSize(), imageSizeF());
    startZoomAnimation(target, targetOffset, false, true, anchor, imgPt);
    revealChromeInternal(true);
}

void ImageViewerDialog::zoomOut()
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    resetWheelAnchor();
    const qreal target = clampZoomValue(zoom_ / 1.25);
    if (qAbs(target - zoom_) < 1e-9) {
        revealChromeInternal(true);
        return;
    }
    const QPointF anchor = viewportCenter();
    const QPointF imgPt = (anchor - offset_) / zoom_;
    const QPointF targetOffset = clampOffsetFor(anchor - imgPt * target, target, viewportSize(), imageSizeF());
    startZoomAnimation(target, targetOffset, false, true, anchor, imgPt);
    revealChromeInternal(true);
}

void ImageViewerDialog::resetZoom()
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    resetWheelAnchor();
    const QPointF targetOffset = centeredOffsetFor(1.0);
    startZoomAnimation(1.0, targetOffset, false, false, QPointF(), QPointF());
    revealChromeInternal(true);
}

void ImageViewerDialog::fitToWindow()
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    resetWheelAnchor();
    const qreal target = fitScale();
    const QPointF targetOffset = fitOffset(target);
    startZoomAnimation(target, targetOffset, true, false, QPointF(), QPointF());
    revealChromeInternal(true);
}

void ImageViewerDialog::panBy(const QPointF& delta)
{
    if (closing_ || hasError_ || !hasValidImage() || !canPan()) {
        return;
    }
    offset_ += delta;
    clampOffset();
    if (canvas_ != nullptr) {
        canvas_->update();
    }
}

void ImageViewerDialog::resetWheelAnchor()
{
    wheelAnchorValid_ = false;
}

void ImageViewerDialog::handleWheel(const QPointF& pos, const QPoint& angleDelta, const QPoint& pixelDelta)
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    qreal exponent = 0.0;
    if (angleDelta.y() != 0) {
        exponent = qreal(angleDelta.y()) / 120.0;
    } else if (pixelDelta.y() != 0) {
        exponent = qreal(pixelDelta.y()) / 60.0;
    }
    if (exponent == 0.0) {
        return;
    }
    stopZoomAnimation();
    const qreal factor = qBound<qreal>(0.5, qPow(1.15, exponent), 2.0);
    const qreal newZoom = clampZoomValue(zoom_ * factor);

    QPointF imgPt;
    if (wheelAnchorValid_ && (pos - wheelAnchorView_).manhattanLength() <= 0.75) {
        imgPt = wheelAnchorImage_;
    } else {
        imgPt = (pos - offset_) / zoom_;
        wheelAnchorValid_ = true;
        wheelAnchorView_ = pos;
        wheelAnchorImage_ = imgPt;
    }
    if (wheelAnchorTimer_ != nullptr) {
        wheelAnchorTimer_->start(250);
    }

    fitMode_ = false;
    if (qAbs(newZoom - zoom_) >= 1e-9) {
        zoom_ = newZoom;
        offset_ = clampOffsetFor(pos - imgPt * zoom_, zoom_, viewportSize(), imageSizeF());
    }
    updateZoomReadout();
    updateCursor();
    revealChromeInternal(true);
}

// ============================================================================
// 鼠标 / 键盘
// ============================================================================

void ImageViewerDialog::handleMousePress(const QPointF& pos, Qt::MouseButton button)
{
    if (closing_ || button != Qt::LeftButton) {
        return;
    }
    setFocus(Qt::MouseFocusReason);
    resetWheelAnchor();
    if (hasError_ || !hasValidImage()) {
        return;
    }
    dragPressed_ = true;
    dragging_ = false;
    pressPos_ = pos;
    dragStartOffset_ = offset_;
    revealChromeInternal(true, true);
}

void ImageViewerDialog::handleMouseMove(const QPointF& pos, Qt::MouseButtons buttons)
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    wheelAnchorValid_ = false;
    if (dragPressed_ && (buttons & Qt::LeftButton) && !dragging_ && canPan()) {
        if ((pos - pressPos_).manhattanLength() > QApplication::startDragDistance()) {
            dragging_ = true;
            stopZoomAnimation();
            fitMode_ = false;
            hideChromeForDrag();
            updateCursor();
        }
    }
    if (dragging_) {
        offset_ = dragStartOffset_ + (pos - pressPos_);
        clampOffset();
        if (canvas_ != nullptr) {
            canvas_->update();
        }
        return;
    }
    if (!hasLastActivityPos_ || (pos - lastActivityPos_).manhattanLength() > 2.0) {
        hasLastActivityPos_ = true;
        lastActivityPos_ = pos;
        revealChromeInternal(true, true);
    }
}

void ImageViewerDialog::handleMouseRelease(const QPointF& pos, Qt::MouseButton button)
{
    Q_UNUSED(pos);
    if (closing_ || button != Qt::LeftButton) {
        return;
    }
    const bool wasDragging = dragging_;
    dragging_ = false;
    dragPressed_ = false;
    if (hasError_ || !hasValidImage()) {
        updateCursor();
        return;
    }
    updateCursor();
    if (wasDragging) {
        if (!pureImageMode_) {
            revealChromeInternal(true, true);
        } else {
            cursorHidden_ = false;
            updateCursor();
            scheduleCursorHide(kCursorIdlePureMs);
        }
    }
}

void ImageViewerDialog::handleDoubleClick(const QPointF& pos)
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    stopZoomAnimation();
    resetWheelAnchor();
    setFocus(Qt::MouseFocusReason);
    dragPressed_ = false;
    dragging_ = false;

    if (fitMode_) {
        const qreal fs = fitScale();
        if (fs >= 1.0 - 0.005) {
            revealChromeInternal(true);
            return;
        }
        const QRectF rect = imageRect();
        if (rect.contains(pos)) {
            const QPointF imgPt = imagePointAt(pos);
            const QPointF targetOffset = clampOffsetFor(pos - imgPt * 1.0, 1.0, viewportSize(), imageSizeF());
            startZoomAnimation(1.0, targetOffset, false, true, pos, imgPt);
        } else {
            const QPointF targetOffset = centeredOffsetFor(1.0);
            startZoomAnimation(1.0, targetOffset, false, false, QPointF(), QPointF());
        }
    } else {
        const qreal target = fitScale();
        const QPointF targetOffset = fitOffset(target);
        startZoomAnimation(target, targetOffset, true, false, QPointF(), QPointF());
    }
    revealChromeInternal(true);
}

bool ImageViewerDialog::isViewerShortcut(const QKeyEvent* event) const
{
    if (event == nullptr) {
        return false;
    }
    switch (event->key()) {
    case Qt::Key_Escape:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_F:
    case Qt::Key_0:
    case Qt::Key_1:
    case Qt::Key_Plus:
    case Qt::Key_Equal:
    case Qt::Key_Minus:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_F10:
    case Qt::Key_Menu:
    case Qt::Key_Space:
    case Qt::Key_F11:
        return true;
    default:
        return false;
    }
}

bool ImageViewerDialog::handleKeyPress(QKeyEvent* event)
{
    if (event == nullptr || closing_) {
        return false;
    }
    const int key = event->key();
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool ctrl = mods.testFlag(Qt::ControlModifier);
    const bool alt = mods.testFlag(Qt::AltModifier);
    const bool meta = mods.testFlag(Qt::MetaModifier);
    const bool shift = mods.testFlag(Qt::ShiftModifier);
    const bool plain = !(ctrl || alt || meta);

    if (key == Qt::Key_Escape) {
        if (!event->isAutoRepeat()) {
            if (menu_ != nullptr && menu_->isVisible()) {
                menu_->close();
            }
            close();
        }
        event->accept();
        return true;
    }
    if (closing_) {
        event->accept();
        return true;
    }
    if (hasError_) {
        if (key == Qt::Key_Tab || key == Qt::Key_Backtab || key == Qt::Key_F || key == Qt::Key_0
            || key == Qt::Key_1 || key == Qt::Key_Plus || key == Qt::Key_Equal || key == Qt::Key_Minus
            || key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Left || key == Qt::Key_Right
            || key == Qt::Key_F10 || key == Qt::Key_Menu || key == Qt::Key_Space || key == Qt::Key_F11) {
            event->accept();
            return true;
        }
        return false;
    }

    if ((key == Qt::Key_Tab || key == Qt::Key_Backtab) && plain) {
        if (!event->isAutoRepeat()) {
            togglePureImageMode();
        }
        event->accept();
        return true;
    }
    if ((key == Qt::Key_F10 && shift && !(ctrl || alt || meta)) || (key == Qt::Key_Menu && plain)) {
        if (canvas_ != nullptr) {
            showContextMenuAt(canvas_->mapToGlobal(QPoint(canvas_->width() / 2, canvas_->height() / 2)));
        } else {
            showContextMenuAt(mapToGlobal(rect().center()));
        }
        event->accept();
        return true;
    }
    if (key == Qt::Key_0 && ctrl && !alt && !meta && !shift) {
        resetZoom();
        event->accept();
        return true;
    }
    if (!alt && !meta) {
        const bool zoomInKey = key == Qt::Key_Plus || key == Qt::Key_Equal;
        const bool zoomOutKey = key == Qt::Key_Minus;
        if (zoomInKey) {
            zoomIn();
            event->accept();
            return true;
        }
        if (zoomOutKey) {
            zoomOut();
            event->accept();
            return true;
        }
    }
    if (plain) {
        if (key == Qt::Key_F) {
            fitToWindow();
            event->accept();
            return true;
        }
        if (key == Qt::Key_0) {
            fitToWindow();
            event->accept();
            return true;
        }
        if (key == Qt::Key_1 && !shift) {
            resetZoom();
            event->accept();
            return true;
        }
        int dx = 0;
        int dy = 0;
        if (key == Qt::Key_Left) {
            dx = 1;
        } else if (key == Qt::Key_Right) {
            dx = -1;
        } else if (key == Qt::Key_Up) {
            dy = 1;
        } else if (key == Qt::Key_Down) {
            dy = -1;
        }
        if (dx != 0 || dy != 0) {
            const int step = shift ? 256 : 64;
            panBy(QPointF(dx * step, dy * step));
            revealChromeInternal(true);
            event->accept();
            return true;
        }
        if (key == Qt::Key_Space || key == Qt::Key_F11) {
            revealChromeInternal(true);
            event->accept();
            return true;
        }
        revealChromeInternal(true);
    }
    return false;
}

void ImageViewerDialog::keyPressEvent(QKeyEvent* event)
{
    if (handleKeyPress(event)) {
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

bool ImageViewerDialog::event(QEvent* event)
{
    if (event->type() == QEvent::ShortcutOverride) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (isViewerShortcut(keyEvent)) {
            keyEvent->accept();
            return true;
        }
    } else if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (handleKeyPress(keyEvent)) {
            keyEvent->accept();
            return true;
        }
    }
    return QDialog::event(event);
}

bool ImageViewerDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == canvas_) {
        if (event->type() == QEvent::KeyPress) {
            auto* keyEvent = static_cast<QKeyEvent*>(event);
            if (handleKeyPress(keyEvent)) {
                keyEvent->accept();
                return true;
            }
        } else if (event->type() == QEvent::ShortcutOverride) {
            auto* keyEvent = static_cast<QKeyEvent*>(event);
            if (isViewerShortcut(keyEvent)) {
                keyEvent->accept();
                return true;
            }
        }
        return QDialog::eventFilter(watched, event);
    }

    bool overlayChild = (watched == overlay_);
    if (!overlayChild && overlay_ != nullptr) {
        overlayChild = overlay_->isAncestorOf(qobject_cast<QWidget*>(watched));
    }
    if (overlayChild) {
        switch (event->type()) {
        case QEvent::Enter:
            setOverlayHovered(true);
            break;
        case QEvent::Leave:
            setOverlayHovered(false);
            break;
        case QEvent::MouseButtonPress:
            revealChromeInternal(true, true);
            break;
        case QEvent::Wheel: {
            auto* wheel = static_cast<QWheelEvent*>(event);
            if (canvas_ != nullptr) {
                const QPointF canvasPos = canvas_->mapFromGlobal(wheel->globalPosition().toPoint());
                handleWheel(canvasPos, wheel->angleDelta(), wheel->pixelDelta());
            }
            wheel->accept();
            return true;
        }
        case QEvent::KeyPress: {
            auto* keyEvent = static_cast<QKeyEvent*>(event);
            if (handleKeyPress(keyEvent)) {
                keyEvent->accept();
                return true;
            }
            break;
        }
        case QEvent::ShortcutOverride: {
            auto* keyEvent = static_cast<QKeyEvent*>(event);
            if (isViewerShortcut(keyEvent)) {
                keyEvent->accept();
                return true;
            }
            break;
        }
        default:
            break;
        }
    }
    return QDialog::eventFilter(watched, event);
}

// ============================================================================
// 悬浮胶囊 / 提示条 / 光标 / 自动隐藏
// ============================================================================

void ImageViewerDialog::setChromeOpacity(qreal opacity)
{
    chromeOpacity_ = qBound<qreal>(0.0, opacity, 1.0);
    if (overlayOpacity_ != nullptr) {
        overlayOpacity_->setOpacity(chromeOpacity_);
    }
    if (shadowOpacity_ != nullptr) {
        shadowOpacity_->setOpacity(chromeOpacity_);
    }
}

void ImageViewerDialog::fadeChrome(bool show, bool instant)
{
    if (overlay_ == nullptr || overlayShadow_ == nullptr) {
        return;
    }
    chromeTargetVisible_ = show;
    if (chromeFadeAnim_ != nullptr) {
        chromeFadeAnim_->stop();
    }
    if (show) {
        overlay_->show();
        overlayShadow_->show();
        layoutChrome();
        overlay_->raise();
        if (hint_ != nullptr && hint_->isVisible()) {
            hint_->raise();
        }
    }
    const qreal target = show ? 1.0 : 0.0;
    if (instant || reduceMotion() || !isVisible()) {
        setChromeOpacity(target);
        if (!show) {
            overlay_->hide();
            overlayShadow_->hide();
        }
        return;
    }
    if (chromeFadeAnim_ == nullptr) {
        setChromeOpacity(target);
        if (!show) {
            overlay_->hide();
            overlayShadow_->hide();
        }
        return;
    }
    chromeFadeAnim_->setDuration(show ? kChromeFadeInMs : kChromeFadeOutMs);
    chromeFadeAnim_->setEasingCurve(show ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    chromeFadeAnim_->setStartValue(chromeOpacity_);
    chromeFadeAnim_->setEndValue(target);
    chromeFadeAnim_->start();
}

void ImageViewerDialog::revealChromeInternal(bool fromUser, bool dismissHint)
{
    if (closing_) {
        return;
    }
    if (hasError_) {
        if (overlay_ != nullptr && !overlay_->isVisible()) {
            overlay_->show();
            if (overlayShadow_ != nullptr) {
                overlayShadow_->show();
            }
            setChromeOpacity(1.0);
        }
        if (cursorHidden_) {
            cursorHidden_ = false;
            updateCursor();
        }
        return;
    }
    if (fromUser && dismissHint && !pureImageMode_ && !initialHintDismissed_) {
        initialHintDismissed_ = true;
        if (hint_ != nullptr && hint_->isVisible() && !hintIsTabToast_) {
            hideHint(false);
        }
    }
    if (cursorHidden_) {
        cursorHidden_ = false;
        updateCursor();
    }
    if (pureImageMode_) {
        scheduleCursorHide(kCursorIdlePureMs);
        return;
    }
    if (overlay_ == nullptr) {
        return;
    }
    if (!overlay_->isVisible()) {
        overlay_->show();
        if (overlayShadow_ != nullptr) {
            overlayShadow_->show();
        }
        layoutChrome();
        overlay_->raise();
        if (hint_ != nullptr && hint_->isVisible()) {
            hint_->raise();
        }
    }
    if (chromeOpacity_ < 0.999 || (chromeFadeAnim_ != nullptr
                                   && chromeFadeAnim_->state() == QAbstractAnimation::Running)) {
        fadeChrome(true);
    }
    if (overlayHovered_) {
        autoHideTimer_->stop();
        cursorHideTimer_->stop();
    } else {
        if (!menuOpen_) {
            scheduleAutoHide(kAutoHideDelayMs);
        }
        scheduleCursorHide(kCursorIdleNormalMs);
    }
}

void ImageViewerDialog::revealChrome()
{
    revealChromeInternal(true, true);
}

void ImageViewerDialog::scheduleAutoHide(int delayMs)
{
    if (autoHideTimer_ == nullptr || closing_ || hasError_ || pureImageMode_ || menuOpen_ || dragging_) {
        return;
    }
    autoHideTimer_->start(delayMs);
}

void ImageViewerDialog::scheduleCursorHide(int delayMs)
{
    if (cursorHideTimer_ == nullptr || closing_ || hasError_ || overlayHovered_ || menuOpen_ || dragging_) {
        return;
    }
    cursorHideTimer_->start(delayMs);
}

void ImageViewerDialog::onAutoHideTimeout()
{
    if (closing_ || hasError_ || pureImageMode_ || dragging_ || menuOpen_ || overlayHovered_) {
        return;
    }
    if (hint_ != nullptr && hint_->isVisible() && !hintIsTabToast_) {
        hideHint(false);
    }
    fadeChrome(false);
}

void ImageViewerDialog::onCursorHideTimeout()
{
    if (closing_ || hasError_ || overlayHovered_ || menuOpen_ || dragging_) {
        return;
    }
    if (!hasValidImage() || pureImageMode_ || !isChromeVisible()) {
        cursorHidden_ = true;
        updateCursor();
    }
}

void ImageViewerDialog::setOverlayHovered(bool hovered)
{
    if (overlayHovered_ == hovered) {
        return;
    }
    overlayHovered_ = hovered;
    if (closing_ || hasError_) {
        return;
    }
    if (hovered) {
        if (autoHideTimer_ != nullptr) {
            autoHideTimer_->stop();
        }
        if (cursorHideTimer_ != nullptr) {
            cursorHideTimer_->stop();
        }
        if (cursorHidden_) {
            cursorHidden_ = false;
            updateCursor();
        }
    } else {
        if (!pureImageMode_) {
            if (isChromeVisible()) {
                scheduleAutoHide(kAutoHideDelayMs);
            }
            scheduleCursorHide(kCursorIdleNormalMs);
        } else {
            scheduleCursorHide(kCursorIdlePureMs);
        }
    }
}

void ImageViewerDialog::hideChromeForDrag()
{
    if (autoHideTimer_ != nullptr) {
        autoHideTimer_->stop();
    }
    if (cursorHideTimer_ != nullptr) {
        cursorHideTimer_->stop();
    }
    initialHintDismissed_ = true;
    if (hint_ != nullptr && hint_->isVisible() && !hintIsTabToast_) {
        hideHint(true);
    }
    fadeChrome(false);
}

void ImageViewerDialog::showInitialHint()
{
    if (hint_ == nullptr || hasError_ || initialHintDismissed_) {
        return;
    }
    hintIsTabToast_ = false;
    hintTargetVisible_ = true;
    if (hintFadeAnim_ != nullptr) {
        hintFadeAnim_->stop();
    }
    hint_->setMessage(QStringLiteral("Esc 退出 · 滚轮缩放 · 拖动平移 · Tab 隐藏控件"));
    layoutHint();
    hintOpacity_ = 1.0;
    if (hintOpacityEffect_ != nullptr) {
        hintOpacityEffect_->setOpacity(1.0);
    }
    hint_->show();
    hint_->raise();
}

void ImageViewerDialog::showTabHint()
{
    if (hint_ == nullptr || hasError_) {
        return;
    }
    hintIsTabToast_ = true;
    hintTargetVisible_ = true;
    hintTimer_->stop();
    if (hintFadeAnim_ != nullptr) {
        hintFadeAnim_->stop();
    }
    hint_->setMessage(QStringLiteral("已隐藏控件 · 按 Tab 显示"));
    layoutHint();
    hint_->show();
    hint_->raise();
    if (reduceMotion() || !isVisible()) {
        hintOpacity_ = 1.0;
        if (hintOpacityEffect_ != nullptr) {
            hintOpacityEffect_->setOpacity(1.0);
        }
    } else if (hintFadeAnim_ != nullptr) {
        const qreal start = hint_->isVisible() ? hintOpacity_ : 0.0;
        hintOpacity_ = start;
        if (hintOpacityEffect_ != nullptr) {
            hintOpacityEffect_->setOpacity(start);
        }
        hintFadeAnim_->setDuration(kHintFadeInMs);
        hintFadeAnim_->setEasingCurve(QEasingCurve::OutCubic);
        hintFadeAnim_->setStartValue(start);
        hintFadeAnim_->setEndValue(1.0);
        hintFadeAnim_->start();
    } else {
        hintOpacity_ = 1.0;
        if (hintOpacityEffect_ != nullptr) {
            hintOpacityEffect_->setOpacity(1.0);
        }
    }
    hintTimer_->start(kHintStayMs);
}

void ImageViewerDialog::hideHint(bool instant)
{
    if (hint_ == nullptr) {
        return;
    }
    initialHintDismissed_ = true;
    hintTargetVisible_ = false;
    if (hintTimer_ != nullptr) {
        hintTimer_->stop();
    }
    if (hintFadeAnim_ != nullptr) {
        hintFadeAnim_->stop();
    }
    if (instant || reduceMotion() || !isVisible() || hintFadeAnim_ == nullptr) {
        hintOpacity_ = 0.0;
        if (hintOpacityEffect_ != nullptr) {
            hintOpacityEffect_->setOpacity(0.0);
        }
        hint_->hide();
        return;
    }
    hintFadeAnim_->setDuration(kHintFadeOutMs);
    hintFadeAnim_->setEasingCurve(QEasingCurve::InCubic);
    hintFadeAnim_->setStartValue(hintOpacity_);
    hintFadeAnim_->setEndValue(0.0);
    hintFadeAnim_->start();
}

void ImageViewerDialog::onHintTimeout()
{
    if (hint_ == nullptr || !hint_->isVisible()) {
        return;
    }
    hintTargetVisible_ = false;
    if (hintFadeAnim_ != nullptr) {
        hintFadeAnim_->stop();
    }
    if (reduceMotion() || !isVisible() || hintFadeAnim_ == nullptr) {
        hintOpacity_ = 0.0;
        if (hintOpacityEffect_ != nullptr) {
            hintOpacityEffect_->setOpacity(0.0);
        }
        hint_->hide();
        return;
    }
    hintFadeAnim_->setDuration(kHintFadeOutMs);
    hintFadeAnim_->setEasingCurve(QEasingCurve::InCubic);
    hintFadeAnim_->setStartValue(hintOpacity_);
    hintFadeAnim_->setEndValue(0.0);
    hintFadeAnim_->start();
}

void ImageViewerDialog::togglePureImageMode()
{
    if (closing_ || hasError_ || !hasValidImage()) {
        return;
    }
    resetWheelAnchor();
    if (!pureImageMode_) {
        pureImageMode_ = true;
        if (autoHideTimer_ != nullptr) {
            autoHideTimer_->stop();
        }
        if (cursorHideTimer_ != nullptr) {
            cursorHideTimer_->stop();
        }
        initialHintDismissed_ = true;
        if (hint_ != nullptr && hint_->isVisible() && !hintIsTabToast_) {
            hideHint(true);
        }
        fadeChrome(false, true);
        cursorHidden_ = false;
        updateCursor();
        scheduleCursorHide(kCursorIdlePureMs);
        if (!tabHintShown_) {
            tabHintShown_ = true;
            showTabHint();
        }
        updateMenuState();
    } else {
        pureImageMode_ = false;
        if (hintTimer_ != nullptr) {
            hintTimer_->stop();
        }
        if (hint_ != nullptr && hintIsTabToast_) {
            hideHint(true);
        }
        cursorHidden_ = false;
        updateCursor();
        revealChromeInternal(false, false);
        updateMenuState();
    }
}

void ImageViewerDialog::setInfoVisible(bool visible)
{
    if (infoVisible_ == visible) {
        return;
    }
    infoVisible_ = visible;
    if (menuShowInfoAction_ != nullptr) {
        menuShowInfoAction_->setChecked(infoVisible_);
    }
    updateChromeState();
    if (!closing_ && !hasError_ && !pureImageMode_) {
        scheduleAutoHide(kAutoHideDelayMs);
    }
}

// ============================================================================
// 右键菜单
// ============================================================================

void ImageViewerDialog::buildContextMenu()
{
    if (menu_ != nullptr) {
        return;
    }
    menu_ = new QMenu(this);
    menu_->setObjectName(QStringLiteral("ImageViewerMenu"));

    menuFitAction_ = menu_->addAction(QStringLiteral("适应窗口\tF"));
    menuFitAction_->setObjectName(QStringLiteral("ImageViewerMenuFit"));
    menuActualAction_ = menu_->addAction(QStringLiteral("原始大小 100%\t1"));
    menuActualAction_->setObjectName(QStringLiteral("ImageViewerMenuActual"));
    menu_->addSeparator();
    menuShowInfoAction_ = menu_->addAction(QStringLiteral("显示图片信息"));
    menuShowInfoAction_->setObjectName(QStringLiteral("ImageViewerMenuShowInfo"));
    menuShowInfoAction_->setCheckable(true);
    menuShowInfoAction_->setChecked(infoVisible_);
    menuToggleChromeAction_ = menu_->addAction(QStringLiteral("隐藏控件\tTab"));
    menuToggleChromeAction_->setObjectName(QStringLiteral("ImageViewerMenuToggleChrome"));
    menu_->addSeparator();
    menuCloseAction_ = menu_->addAction(QStringLiteral("关闭\tEsc"));
    menuCloseAction_->setObjectName(QStringLiteral("ImageViewerMenuClose"));

    connect(menuFitAction_, &QAction::triggered, this, [this](bool) { fitToWindow(); });
    connect(menuActualAction_, &QAction::triggered, this, [this](bool) { resetZoom(); });
    connect(menuShowInfoAction_, &QAction::triggered, this, [this](bool checked) { setInfoVisible(checked); });
    connect(menuToggleChromeAction_, &QAction::triggered, this, [this](bool) { togglePureImageMode(); });
    connect(menuCloseAction_, &QAction::triggered, this, [this](bool) { close(); });
    connect(menu_, &QMenu::aboutToShow, this, &ImageViewerDialog::onMenuAboutToShow);
    connect(menu_, &QMenu::aboutToHide, this, &ImageViewerDialog::onMenuAboutToHide);
}

void ImageViewerDialog::updateMenuState()
{
    if (menu_ == nullptr) {
        return;
    }
    const bool valid = hasValidImage();
    if (menuFitAction_ != nullptr) {
        menuFitAction_->setEnabled(valid);
    }
    if (menuActualAction_ != nullptr) {
        menuActualAction_->setEnabled(valid);
    }
    if (menuShowInfoAction_ != nullptr) {
        menuShowInfoAction_->setEnabled(valid);
        menuShowInfoAction_->setChecked(infoVisible_);
    }
    if (menuToggleChromeAction_ != nullptr) {
        menuToggleChromeAction_->setEnabled(valid);
        menuToggleChromeAction_->setText(pureImageMode_ ? QStringLiteral("显示控件\tTab")
                                                       : QStringLiteral("隐藏控件\tTab"));
    }
    if (menuCloseAction_ != nullptr) {
        menuCloseAction_->setEnabled(true);
    }
}

void ImageViewerDialog::showContextMenuAt(const QPoint& globalPos)
{
    if (closing_) {
        return;
    }
    buildContextMenu();
    updateMenuState();
    const QPoint pos = globalPos.isNull()
        ? (canvas_ != nullptr ? canvas_->mapToGlobal(canvas_->rect().center()) : mapToGlobal(rect().center()))
        : globalPos;
    menu_->popup(pos);
}

void ImageViewerDialog::onMenuAboutToShow()
{
    menuOpen_ = true;
    if (autoHideTimer_ != nullptr) {
        autoHideTimer_->stop();
    }
    if (cursorHideTimer_ != nullptr) {
        cursorHideTimer_->stop();
    }
    if (cursorHidden_) {
        cursorHidden_ = false;
        updateCursor();
    }
}

void ImageViewerDialog::onMenuAboutToHide()
{
    menuOpen_ = false;
    if (closing_ || hasError_) {
        return;
    }
    if (!pureImageMode_) {
        if (!overlayHovered_) {
            scheduleAutoHide(kAutoHideDelayMs);
        }
        scheduleCursorHide(kCursorIdleNormalMs);
    } else {
        scheduleCursorHide(kCursorIdlePureMs);
    }
}

} // namespace qingmo
