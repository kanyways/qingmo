// QingMo - 文档本地历史版本时间线对话框实现
#include "ui/historydialog.h"

#include "theme.h"
#include "ui/appicons.h"

#include <QAbstractItemView>
#include <QDateTime>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QModelIndex>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTextCursor>
#include <QVBoxLayout>

namespace qingmo {

namespace {

/** 列表条目数据角色：版本 id。 */
constexpr int kIdRole = Qt::UserRole;
/** 列表条目数据角色：创建时间（毫秒）。 */
constexpr int kTimestampRole = Qt::UserRole + 1;
/** 列表条目数据角色：标签（可能为空）。 */
constexpr int kLabelRole = Qt::UserRole + 2;
/** 列表条目数据角色：完整 SHA-256 摘要。 */
constexpr int kHashRole = Qt::UserRole + 3;
/** 列表条目数据角色：正文 UTF-8 字节数。 */
constexpr int kSizeRole = Qt::UserRole + 4;
/** 列表条目数据角色：格式化后的本地时间。 */
constexpr int kTimeTextRole = Qt::UserRole + 5;
/** 列表条目数据角色：格式化后的大小。 */
constexpr int kSizeTextRole = Qt::UserRole + 6;

/** 列表/空态页面索引。 */
constexpr int kListPageIndex = 0;
constexpr int kEmptyPageIndex = 1;

/** 颜色有效则返回自身，否则返回回退色。 */
QColor validColor(const QColor& color, const QColor& fallback)
{
    return color.isValid() ? color : fallback;
}

/** 按权重混合两色（weight 越大越接近 to）。 */
QColor mixColor(const QColor& from, const QColor& to, qreal weight)
{
    const qreal w = qBound<qreal>(0.0, weight, 1.0);
    return QColor(qRound(from.red() * (1.0 - w) + to.red() * w),
                  qRound(from.green() * (1.0 - w) + to.green() * w),
                  qRound(from.blue() * (1.0 - w) + to.blue() * w));
}

/** 确保前景色分别与两个背景色满足指定对比度。 */
QColor ensureOnBackgrounds(const QColor& foreground,
                           const QColor& background1,
                           const QColor& background2,
                           qreal minRatio)
{
    QColor result = ensureContrast(foreground, background1, minRatio);
    if (background2.isValid() && background2 != background1) {
        result = ensureContrast(result, background2, minRatio);
    }
    return result;
}

/** 本地时间格式 yyyy-MM-dd HH:mm:ss。 */
QString formatTimestamp(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

/** 将字节数格式化为 B / KB / MB。 */
QString formatByteSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    const double kb = static_cast<double>(bytes) / 1024.0;
    if (kb < 1024.0) {
        return QStringLiteral("%1 KB").arg(QString::number(kb, 'f', 1));
    }
    return QStringLiteral("%1 MB").arg(QString::number(kb / 1024.0, 'f', 2));
}

/** 将颜色转为 QSS 颜色文本。 */
QString cssColor(const QColor& color)
{
    if (color.alpha() >= 255) {
        return color.name(QColor::HexRgb);
    }
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(color.alpha());
}

} // namespace

/**
 * 历史版本时间线条目绘制委托：
 * 第一行展示本地时间、标签胶囊与大小；第二行展示内容摘要短哈希。
 */
class HistoryItemDelegate : public QStyledItemDelegate
{
public:
    explicit HistoryItemDelegate(QObject* parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    /** 更新主题配色。 */
    void setColors(const HistoryDialogColors& colors)
    {
        colors_ = colors;
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        Q_UNUSED(index);
        return QSize(option.rect.width(), qMax(64, option.fontMetrics.height() * 2 + 28));
    }

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        if (!painter) {
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
        const QRectF card = QRectF(option.rect).adjusted(4, 3, -4, -3);
        if (selected) {
            painter->setPen(QPen(colors_.accent, 1.0));
            painter->setBrush(colors_.accentSoft);
            painter->drawRoundedRect(card, 8, 8);
        } else if (hovered) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(colors_.hover);
            painter->drawRoundedRect(card, 8, 8);
        }

        painter->setClipRect(option.rect);
        const QString timeText = index.data(kTimeTextRole).toString();
        const QString sizeText = index.data(kSizeTextRole).toString();
        const QString labelText = index.data(kLabelRole).toString();
        const QString hash = index.data(kHashRole).toString();

        const QColor primary = selected ? colors_.selectedText : colors_.text;
        const QColor secondary = selected ? colors_.selectedText : colors_.muted;

        QFont titleFont = option.font;
        titleFont.setBold(true);
        QFont metaFont = option.font;
        if (metaFont.pointSizeF() > 0) {
            metaFont.setPointSizeF(qMax(7.5, metaFont.pointSizeF() - 1.0));
        } else if (metaFont.pixelSize() > 0) {
            metaFont.setPixelSize(qMax(10, metaFont.pixelSize() - 2));
        }
        const QFontMetrics titleFm(titleFont);
        const QFontMetrics metaFm(metaFont);

        const qreal left = card.left() + 12.0;
        const qreal right = card.right() - 12.0;
        const qreal top = card.top() + 9.0;

        // 第一行左侧：时间（加粗主色）
        painter->setFont(titleFont);
        painter->setPen(primary);
        const qreal timeWidth = titleFm.horizontalAdvance(timeText);
        const qreal lineHeight = titleFm.height();
        painter->drawText(QRectF(left, top, timeWidth + 2.0, lineHeight),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          timeText);

        // 第一行右侧：大小（弱化色）
        painter->setFont(metaFont);
        const qreal sizeWidth = metaFm.horizontalAdvance(sizeText);
        const QColor sizeColor = selected ? colors_.selectedText : colors_.muted;
        painter->setPen(sizeColor);
        const QRectF sizeRect(right - sizeWidth - 1.0, top, sizeWidth + 2.0, lineHeight);
        painter->drawText(sizeRect, Qt::AlignRight | Qt::AlignVCenter, sizeText);

        // 第二行：左侧内容摘要短哈希，右侧标签胶囊（空间不足时省略标签）
        const QString shortHash = hash.left(8);
        const QString summaryText = shortHash.isEmpty()
            ? QStringLiteral("无内容摘要")
            : QStringLiteral("内容摘要 %1").arg(shortHash);
        const qreal secondTop = top + lineHeight + 4.0;
        qreal summaryRight = right;
        if (!labelText.isEmpty()) {
            const qreal maxPillWidth = qMax<qreal>(0.0, (right - left) * 0.45);
            const QString pillText = metaFm.elidedText(labelText, Qt::ElideRight,
                                                      qMax(0, int(maxPillWidth) - 14));
            const qreal pillWidth = qMin(maxPillWidth,
                                         static_cast<qreal>(metaFm.horizontalAdvance(pillText) + 14));
            if (pillWidth >= metaFm.horizontalAdvance(QStringLiteral("…")) + 16.0) {
                const qreal pillHeight = metaFm.height() + 4.0;
                const QRectF pillRect(right - pillWidth,
                                      secondTop + (metaFm.height() + 2.0 - pillHeight) / 2.0,
                                      pillWidth,
                                      pillHeight);
                const QColor pillBg = selected ? colors_.accent : colors_.accentSoft;
                const QColor pillFg = selected
                    ? ensureContrast(colors_.accentText, colors_.accent, 4.5)
                    : ensureContrast(colors_.accentOnPanel, colors_.accentSoft, 4.5);
                painter->setPen(Qt::NoPen);
                painter->setBrush(pillBg);
                painter->drawRoundedRect(pillRect, pillHeight / 2.0, pillHeight / 2.0);
                painter->setPen(pillFg);
                painter->drawText(pillRect.adjusted(7, 0, -7, 0),
                                  Qt::AlignCenter,
                                  pillText);
                summaryRight = right - pillWidth - 8.0;
            }
        }
        painter->setFont(metaFont);
        painter->setPen(secondary);
        const qreal summaryWidth = qMax<qreal>(0.0, summaryRight - left);
        const QString elidedSummary = metaFm.elidedText(summaryText, Qt::ElideRight,
                                                        qMax(0, int(summaryWidth)));
        painter->drawText(QRectF(left, secondTop, summaryWidth, metaFm.height() + 2.0),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          elidedSummary);

        painter->restore();
    }

private:
    /** 当前主题配色。 */
    HistoryDialogColors colors_;
};

HistoryDialog::HistoryDialog(const QString& documentPath, HistoryStore* store, QWidget* parent)
    : QDialog(parent)
    , store_(store)
    , documentPath_(HistoryStore::normalizeDocumentPath(documentPath))
{
    buildUi();
    applyColors();
    refresh();
    updateIcons();
}

HistoryDialog::~HistoryDialog() = default;

void HistoryDialog::buildUi()
{
    setObjectName(QStringLiteral("HistoryDialog"));
    setWindowTitle(QStringLiteral("历史版本"));
    setAccessibleName(QStringLiteral("历史版本"));
    resize(780, 540);
    setMinimumSize(600, 400);

    // 背景由内部表面控件承载，避免在顶层 QDialog 上设置背景 QSS 干扰调用方调色板刷新。
    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);
    auto* surface = new QWidget(this);
    surface->setObjectName(QStringLiteral("HistorySurface"));
    surface->setAttribute(Qt::WA_StyledBackground, true);
    outerLayout->addWidget(surface);

    auto* rootLayout = new QVBoxLayout(surface);
    rootLayout->setContentsMargins(20, 18, 20, 16);
    rootLayout->setSpacing(12);

    // 顶部标题与版本数量
    titleLabel_ = new QLabel(QStringLiteral("历史版本"), this);
    titleLabel_->setObjectName(QStringLiteral("HistoryTitleLabel"));
    countLabel_ = new QLabel(QStringLiteral("共 0 个版本"), this);
    countLabel_->setObjectName(QStringLiteral("HistoryCountLabel"));
    countLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    countLabel_->setToolTip(QStringLiteral("当前文档保存的历史版本数量"));

    auto* headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(8);
    headerRow->addWidget(titleLabel_);
    headerRow->addStretch(1);
    headerRow->addWidget(countLabel_);
    rootLayout->addLayout(headerRow);

    docLabel_ = new QLabel(this);
    docLabel_->setObjectName(QStringLiteral("HistoryDocLabel"));
    docLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rootLayout->addWidget(docLabel_);

    // 左侧时间线 / 空态；右侧只读预览
    listStack_ = new QStackedWidget(this);
    listStack_->setObjectName(QStringLiteral("HistoryListStack"));
    listStack_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    list_ = new QListWidget(listStack_);
    list_->setObjectName(QStringLiteral("HistoryList"));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setAlternatingRowColors(false);
    list_->setTextElideMode(Qt::ElideRight);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setMouseTracking(true);
    list_->viewport()->setMouseTracking(true);
    list_->viewport()->setAttribute(Qt::WA_Hover, true);
    list_->setAccessibleName(QStringLiteral("历史版本列表"));
    list_->setAccessibleDescription(QStringLiteral("按时间倒序排列的文档历史版本"));
    list_->setToolTip(QStringLiteral("选择一个历史版本查看右侧内容预览"));
    delegate_ = new HistoryItemDelegate(list_);
    list_->setItemDelegate(delegate_);
    list_->setUniformItemSizes(true);

    emptyPage_ = new QFrame(listStack_);
    emptyPage_->setObjectName(QStringLiteral("HistoryEmptyPage"));
    emptyPage_->setAttribute(Qt::WA_StyledBackground, true);
    emptyPage_->setFrameShape(QFrame::NoFrame);
    auto* emptyLayout = new QVBoxLayout(emptyPage_);
    emptyLayout->setContentsMargins(28, 28, 28, 28);
    emptyLayout->setSpacing(10);

    emptyIconLabel_ = new QLabel(emptyPage_);
    emptyIconLabel_->setObjectName(QStringLiteral("HistoryEmptyIcon"));
    emptyIconLabel_->setAlignment(Qt::AlignCenter);
    emptyIconLabel_->setFixedSize(48, 48);
    emptyLabel_ = new QLabel(emptyPage_);
    emptyLabel_->setObjectName(QStringLiteral("HistoryEmptyLabel"));
    emptyLabel_->setWordWrap(true);
    emptyLabel_->setAlignment(Qt::AlignCenter);
    emptyLabel_->setTextFormat(Qt::PlainText);
    emptyLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    emptyDetailLabel_ = new QLabel(emptyPage_);
    emptyDetailLabel_->setObjectName(QStringLiteral("HistoryEmptyDetailLabel"));
    emptyDetailLabel_->setWordWrap(true);
    emptyDetailLabel_->setAlignment(Qt::AlignCenter);
    emptyDetailLabel_->setTextFormat(Qt::PlainText);
    emptyDetailLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    emptyLayout->addStretch(1);
    emptyLayout->addWidget(emptyIconLabel_, 0, Qt::AlignHCenter);
    emptyLayout->addSpacing(4);
    emptyLayout->addWidget(emptyLabel_);
    emptyLayout->addWidget(emptyDetailLabel_);
    emptyLayout->addStretch(1);

    listStack_->addWidget(list_);
    listStack_->addWidget(emptyPage_);
    listStack_->setCurrentWidget(list_);

    auto* rightWidget = new QWidget(this);
    rightWidget->setObjectName(QStringLiteral("HistoryPreviewPanel"));
    auto* rightLayout = new QVBoxLayout(rightWidget);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(8);

    previewTitleLabel_ = new QLabel(QStringLiteral("版本预览"), rightWidget);
    previewTitleLabel_->setObjectName(QStringLiteral("HistoryPreviewTitleLabel"));
    previewMetaLabel_ = new QLabel(QStringLiteral("未选择版本"), rightWidget);
    previewMetaLabel_->setObjectName(QStringLiteral("HistoryPreviewMetaLabel"));
    previewMetaLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    previewMetaLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto* previewHeader = new QHBoxLayout();
    previewHeader->setContentsMargins(0, 0, 0, 0);
    previewHeader->setSpacing(10);
    previewHeader->addWidget(previewTitleLabel_);
    previewHeader->addWidget(previewMetaLabel_, 1);
    rightLayout->addLayout(previewHeader);

    preview_ = new QPlainTextEdit(rightWidget);
    preview_->setObjectName(QStringLiteral("HistoryPreview"));
    preview_->setReadOnly(true);
    preview_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    preview_->setPlaceholderText(QStringLiteral("选择左侧版本查看内容预览"));
    preview_->setAccessibleName(QStringLiteral("历史版本内容预览"));
    preview_->setAccessibleDescription(QStringLiteral("只读预览选中历史版本的正文"));
    preview_->setToolTip(QStringLiteral("只读预览，可选中并复制内容"));
    preview_->setTabChangesFocus(true);
    preview_->setMinimumWidth(260);
    QFont monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    monoFont.setStyleHint(QFont::Monospace);
    preview_->setFont(monoFont);
    rightLayout->addWidget(preview_, 1);

    auto* contentLayout = new QHBoxLayout();
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(12);
    contentLayout->addWidget(listStack_, 2);
    contentLayout->addWidget(rightWidget, 3);
    rootLayout->addLayout(contentLayout, 1);

    // 底部状态提示
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("HistoryStatusLabel"));
    statusLabel_->setWordWrap(true);
    statusLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    statusLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    statusLabel_->setVisible(false);
    rootLayout->addWidget(statusLabel_);

    // 底部按钮
    refreshButton_ = new QPushButton(QStringLiteral("刷新"), this);
    refreshButton_->setObjectName(QStringLiteral("HistoryRefreshButton"));
    refreshButton_->setToolTip(QStringLiteral("重新读取历史版本时间线"));
    refreshButton_->setAccessibleName(QStringLiteral("刷新历史版本列表"));
    restoreButton_ = new QPushButton(QStringLiteral("恢复此版本"), this);
    restoreButton_->setObjectName(QStringLiteral("HistoryRestoreButton"));
    restoreButton_->setToolTip(QStringLiteral("将选中版本的内容载入当前文档（覆盖前会确认）"));
    restoreButton_->setAccessibleName(QStringLiteral("恢复选中的历史版本"));
    deleteButton_ = new QPushButton(QStringLiteral("删除此版本"), this);
    deleteButton_->setObjectName(QStringLiteral("HistoryDeleteButton"));
    deleteButton_->setToolTip(QStringLiteral("删除当前选中的历史版本（不可撤销）"));
    deleteButton_->setAccessibleName(QStringLiteral("删除选中的历史版本"));
    clearButton_ = new QPushButton(QStringLiteral("清空历史"), this);
    clearButton_->setObjectName(QStringLiteral("HistoryClearButton"));
    clearButton_->setToolTip(QStringLiteral("删除当前文档的全部历史版本（不可撤销）"));
    clearButton_->setAccessibleName(QStringLiteral("清空当前文档的历史版本"));
    closeButton_ = new QPushButton(QStringLiteral("关闭"), this);
    closeButton_->setObjectName(QStringLiteral("HistoryCloseButton"));
    closeButton_->setToolTip(QStringLiteral("关闭历史版本窗口 (Esc)"));
    closeButton_->setAccessibleName(QStringLiteral("关闭历史版本窗口"));
    for (QPushButton* button : {refreshButton_, restoreButton_, deleteButton_, clearButton_, closeButton_}) {
        button->setAutoDefault(false);
    }
    restoreButton_->setDefault(true);
    refreshButton_->setDefault(false);
    deleteButton_->setDefault(false);
    clearButton_->setDefault(false);
    closeButton_->setDefault(false);

    auto* buttonLayout = new QHBoxLayout();
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(8);
    buttonLayout->addWidget(refreshButton_);
    buttonLayout->addWidget(deleteButton_);
    buttonLayout->addWidget(clearButton_);
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(restoreButton_);
    buttonLayout->addWidget(closeButton_);
    rootLayout->addLayout(buttonLayout);

    setTabOrder(list_, preview_);
    setTabOrder(preview_, refreshButton_);
    setTabOrder(refreshButton_, deleteButton_);
    setTabOrder(deleteButton_, clearButton_);
    setTabOrder(clearButton_, restoreButton_);
    setTabOrder(restoreButton_, closeButton_);

    connect(refreshButton_, &QPushButton::clicked, this, &HistoryDialog::refresh);
    connect(restoreButton_, &QPushButton::clicked, this, [this]() {
        const qint64 id = selectedVersionId();
        if (id > 0) {
            restoreVersion(id);
        }
    });
    connect(deleteButton_, &QPushButton::clicked, this, [this]() {
        const qint64 id = selectedVersionId();
        if (id > 0) {
            deleteVersion(id, true);
        }
    });
    connect(clearButton_, &QPushButton::clicked, this, [this]() { clearHistory(true); });
    connect(closeButton_, &QPushButton::clicked, this, &QDialog::reject);
    connect(list_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem*, QListWidgetItem*) { updateSelectedVersion(); });
}

void HistoryDialog::applyColors()
{
    if (applyingStyle_) {
        return;
    }
    if (!hasTheme_) {
        colors_ = colorsFromPalette();
    }
    applyingStyle_ = true;
    const QString qss = buildStyleSheet(colors_);
    if (styleSheet() != qss) {
        setStyleSheet(qss);
        // 显式设置主题且首次 show 之前切换时强制重新 polish（含子控件），
        // 避免沿用浅色调色板/列表视图缓存；调色板回退路径保持调用方 palette 不被重写。
        if (hasTheme_) {
            if (QStyle* s = style()) {
                s->unpolish(this);
                s->polish(this);
            }
            const QList<QWidget*> children = findChildren<QWidget*>();
            for (QWidget* child : children) {
                if (QStyle* childStyle = child->style()) {
                    childStyle->unpolish(child);
                    childStyle->polish(child);
                }
            }
        }
        update();
    }
    if (delegate_) {
        delegate_->setColors(colors_);
    }
    applyingStyle_ = false;
    updateIcons();
    if (list_ && list_->viewport()) {
        list_->viewport()->update();
    }
}

void HistoryDialog::setTheme(const Theme& theme)
{
    colors_ = colorsFromTheme(theme);
    hasTheme_ = true;
    applyColors();
}

HistoryDialogColors HistoryDialog::colorsFromPalette() const
{
    const QPalette pal = palette();
    const QColor window = validColor(pal.color(QPalette::Window), QColor(Qt::white));
    const QColor base = validColor(pal.color(QPalette::Base), window);
    QColor preferredText = pal.color(QPalette::Text);
    if (!preferredText.isValid()) {
        preferredText = pal.color(QPalette::WindowText);
    }
    if (!preferredText.isValid()) {
        preferredText = QColor(Qt::black);
    }

    HistoryDialogColors c;
    c.windowBg = window;
    c.panelBg = base;
    c.dark = window.lightness() < 128;
    c.text = ensureOnBackgrounds(preferredText, c.panelBg, c.windowBg, 7.0);
    c.muted = ensureOnBackgrounds(mixColor(c.text, c.panelBg, 0.45),
                                  c.panelBg,
                                  c.windowBg,
                                  4.5);
    c.border = mixColor(c.panelBg, c.text, c.dark ? 0.28 : 0.20);

    QColor highlight = pal.color(QPalette::Highlight);
    if (!highlight.isValid()) {
        highlight = QColor(QStringLiteral("#2F6FEB"));
    }
    c.accent = highlight;
    QColor highlightedText = pal.color(QPalette::HighlightedText);
    if (!highlightedText.isValid()) {
        highlightedText = c.dark ? QColor(Qt::black) : QColor(Qt::white);
    }
    c.accentText = ensureContrast(highlightedText, c.accent, 4.5);
    c.accentOnPanel = ensureOnBackgrounds(c.accent, c.panelBg, c.windowBg, 4.5);
    c.accentSoft = mixColor(c.panelBg, c.accent, c.dark ? 0.24 : 0.14);
    c.selectedText = ensureContrast(c.accentOnPanel, c.accentSoft, 4.5);
    c.hover = mixColor(c.panelBg, c.text, c.dark ? 0.10 : 0.06);

    c.editorBg = base;
    QColor editorPreferred = pal.color(QPalette::Text);
    if (!editorPreferred.isValid()) {
        editorPreferred = preferredText;
    }
    c.editorText = ensureContrast(editorPreferred, c.editorBg, 7.0);
    c.selectionBg = mixColor(c.editorBg, c.accent, 0.30);

    const QColor dangerBase = c.dark ? QColor(QStringLiteral("#F97066"))
                                     : QColor(QStringLiteral("#B42318"));
    c.danger = ensureOnBackgrounds(dangerBase, c.panelBg, c.windowBg, 4.5);
    c.dangerBg = mixColor(c.panelBg, c.danger, c.dark ? 0.20 : 0.10);
    c.dangerBorder = mixColor(c.panelBg, c.danger, 0.45);
    return c;
}

HistoryDialogColors HistoryDialog::colorsFromTheme(const Theme& theme) const
{
    const HistoryDialogColors fallback = colorsFromPalette();
    HistoryDialogColors c;
    c.dark = theme.dark;
    c.windowBg = validColor(theme.windowBg, fallback.windowBg);
    c.panelBg = validColor(theme.panelBg, fallback.panelBg);
    c.border = validColor(theme.border, fallback.border);
    c.text = ensureOnBackgrounds(validColor(theme.text, fallback.text),
                                 c.panelBg,
                                 c.windowBg,
                                 7.0);
    c.muted = ensureOnBackgrounds(validColor(theme.muted, c.text),
                                  c.panelBg,
                                  c.windowBg,
                                  4.5);
    c.accent = validColor(theme.accent, fallback.accent);
    // Theme 未单独提供强调色上的文字色：由亮/暗主题推导初始前景，再由 ensureContrast 保证 4.5:1。
    c.accentText = ensureContrast(c.dark ? QColor(Qt::black) : QColor(Qt::white),
                                  c.accent,
                                  4.5);
    c.accentOnPanel = ensureOnBackgrounds(c.accent, c.panelBg, c.windowBg, 4.5);
    c.accentSoft = mixColor(c.panelBg, c.accent, c.dark ? 0.22 : 0.12);
    c.selectedText = ensureContrast(c.accentOnPanel, c.accentSoft, 4.5);
    c.hover = validColor(theme.hover, mixColor(c.panelBg, c.text, c.dark ? 0.10 : 0.06));

    c.editorBg = validColor(theme.editorBg, c.panelBg);
    c.editorText = ensureContrast(validColor(theme.editorText, c.text), c.editorBg, 7.0);
    c.selectionBg = validColor(theme.editorSelection, mixColor(c.editorBg, c.accent, 0.30));

    const QColor dangerBase = c.dark ? QColor(QStringLiteral("#F97066"))
                                     : QColor(QStringLiteral("#B42318"));
    c.danger = ensureOnBackgrounds(dangerBase, c.panelBg, c.windowBg, 4.5);
    c.dangerBg = mixColor(c.panelBg, c.danger, c.dark ? 0.20 : 0.10);
    c.dangerBorder = mixColor(c.panelBg, c.danger, 0.45);
    return c;
}

QString HistoryDialog::buildStyleSheet(const HistoryDialogColors& colors) const
{
    QString qss = QStringLiteral(R"QSS(
QWidget#HistorySurface { background: %windowBg%; }
QLabel#HistoryTitleLabel { color: %text%; font-size: 14pt; font-weight: bold; }
QLabel#HistoryDocLabel { color: %muted%; font-size: 9pt; }
QLabel#HistoryCountLabel { color: %muted%; font-size: 9pt; font-weight: bold; }
QListWidget#HistoryList { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 12px; padding: 6px; outline: 0; }
QListWidget#HistoryList:focus { border: 2px solid %accent%; padding: 5px; }
QListWidget#HistoryList::item { border: none; padding: 0; background: transparent; }
QListWidget#HistoryList::item:selected { background: transparent; color: %text%; }
QFrame#HistoryEmptyPage { background: %panelBg%; border: 1px solid %border%; border-radius: 12px; }
QLabel#HistoryEmptyLabel { color: %text%; font-size: 11pt; font-weight: bold; }
QLabel#HistoryEmptyDetailLabel { color: %muted%; font-size: 9pt; }
QLabel#HistoryEmptyDetailLabel[tone="error"] { color: %danger%; }
QLabel#HistoryPreviewTitleLabel { color: %text%; font-size: 11pt; font-weight: bold; }
QLabel#HistoryPreviewMetaLabel { color: %muted%; font-size: 9pt; }
QPlainTextEdit#HistoryPreview { background: %editorBg%; color: %editorText%; border: 1px solid %border%; border-radius: 12px; padding: 12px; font-family: "JetBrains Mono", "DejaVu Sans Mono", "Cascadia Code", "Consolas", "Menlo", monospace; font-size: 10pt; selection-background-color: %selectionBg%; selection-color: %editorText%; }
QPlainTextEdit#HistoryPreview:focus { border: 2px solid %accent%; padding: 11px; }
QLabel#HistoryStatusLabel { color: %muted%; font-size: 9pt; font-weight: bold; }
QLabel#HistoryStatusLabel[tone="info"] { color: %accentOnPanel%; }
QLabel#HistoryStatusLabel[tone="error"] { color: %danger%; }
QPushButton#HistoryRefreshButton, QPushButton#HistoryCloseButton { background: %panelBg%; color: %text%; border: 1px solid %border%; border-radius: 8px; padding: 6px 14px; }
QPushButton#HistoryRefreshButton:hover, QPushButton#HistoryCloseButton:hover { background: %hover%; }
QPushButton#HistoryRefreshButton:pressed, QPushButton#HistoryCloseButton:pressed { background: %accentSoft%; }
QPushButton#HistoryRefreshButton:focus, QPushButton#HistoryCloseButton:focus { border: 2px solid %accent%; padding: 5px 13px; }
QPushButton#HistoryRefreshButton:disabled, QPushButton#HistoryCloseButton:disabled { color: %muted%; }
QPushButton#HistoryRestoreButton { background: %accent%; color: %accentText%; border: 1px solid %accent%; border-radius: 8px; padding: 6px 18px; font-weight: bold; }
QPushButton#HistoryRestoreButton:hover { background: %accentHover%; border-color: %accentHover%; }
QPushButton#HistoryRestoreButton:pressed { background: %accentPressed%; border-color: %accentPressed%; }
QPushButton#HistoryRestoreButton:focus { border: 2px solid %text%; padding: 5px 17px; }
QPushButton#HistoryRestoreButton:disabled { background: %panelBg%; color: %muted%; border-color: %border%; font-weight: normal; }
QPushButton#HistoryDeleteButton, QPushButton#HistoryClearButton { background: transparent; color: %danger%; border: 1px solid transparent; border-radius: 8px; padding: 6px 12px; }
QPushButton#HistoryDeleteButton:hover, QPushButton#HistoryClearButton:hover { background: %dangerBg%; border-color: %dangerBorder%; }
QPushButton#HistoryDeleteButton:pressed, QPushButton#HistoryClearButton:pressed { background: %dangerBgPressed%; border-color: %danger%; }
QPushButton#HistoryDeleteButton:focus, QPushButton#HistoryClearButton:focus { border: 2px solid %accent%; padding: 5px 11px; }
QPushButton#HistoryDeleteButton:disabled, QPushButton#HistoryClearButton:disabled { color: %muted%; }
)QSS");

    const QColor accentHover = mixColor(colors.accent,
                                        colors.dark ? QColor(Qt::white) : QColor(Qt::black),
                                        0.12);
    const QColor accentPressed = mixColor(colors.accent,
                                          colors.dark ? QColor(Qt::black) : QColor(Qt::black),
                                          0.22);
    const QColor dangerBgPressed = mixColor(colors.panelBg,
                                            colors.danger,
                                            colors.dark ? 0.30 : 0.18);

    auto put = [&qss](const QString& token, const QColor& color) {
        qss.replace(token, cssColor(color));
    };
    put(QStringLiteral("%windowBg%"), colors.windowBg);
    put(QStringLiteral("%panelBg%"), colors.panelBg);
    put(QStringLiteral("%border%"), colors.border);
    put(QStringLiteral("%text%"), colors.text);
    put(QStringLiteral("%muted%"), colors.muted);
    put(QStringLiteral("%accent%"), colors.accent);
    put(QStringLiteral("%accentText%"), colors.accentText);
    put(QStringLiteral("%accentSoft%"), colors.accentSoft);
    put(QStringLiteral("%accentOnPanel%"), colors.accentOnPanel);
    put(QStringLiteral("%accentHover%"), accentHover);
    put(QStringLiteral("%accentPressed%"), accentPressed);
    put(QStringLiteral("%hover%"), colors.hover);
    put(QStringLiteral("%editorBg%"), colors.editorBg);
    put(QStringLiteral("%editorText%"), colors.editorText);
    put(QStringLiteral("%selectionBg%"), colors.selectionBg);
    put(QStringLiteral("%danger%"), colors.danger);
    put(QStringLiteral("%dangerBg%"), colors.dangerBg);
    put(QStringLiteral("%dangerBgPressed%"), dangerBgPressed);
    put(QStringLiteral("%dangerBorder%"), colors.dangerBorder);
    return qss;
}

void HistoryDialog::updateIcons()
{
    if (refreshButton_) {
        refreshButton_->setIcon(makeAppIcon(AppIcon::Refresh, colors_.text));
    }
    if (restoreButton_) {
        restoreButton_->setIcon(makeAppIcon(AppIcon::Undo, colors_.accentText));
    }
    if (deleteButton_) {
        deleteButton_->setIcon(makeAppIcon(AppIcon::Delete, colors_.danger));
    }
    if (clearButton_) {
        clearButton_->setIcon(makeAppIcon(AppIcon::Delete, colors_.danger));
    }
    if (closeButton_) {
        closeButton_->setIcon(makeAppIcon(AppIcon::Close, colors_.text));
    }
    if (emptyIconLabel_) {
        const QColor iconColor = errorState_ ? colors_.danger : colors_.muted;
        const AppIcon kind = errorState_ ? AppIcon::Delete : AppIcon::Refresh;
        emptyIconLabel_->setPixmap(makeAppIcon(kind, iconColor).pixmap(40, 40));
    }
}

void HistoryDialog::updateHeader()
{
    if (docLabel_) {
        if (documentPath_.isEmpty()) {
            docLabel_->setText(QStringLiteral("文件：未保存文档"));
            docLabel_->setToolTip(QStringLiteral("当前文档尚未保存，保存后会自动记录历史版本"));
        } else {
            docLabel_->setText(QStringLiteral("文件：%1").arg(QFileInfo(documentPath_).fileName()));
            docLabel_->setToolTip(documentPath_);
        }
    }
    if (countLabel_) {
        countLabel_->setText(QStringLiteral("共 %1 个版本").arg(versions_.size()));
    }
}

void HistoryDialog::updateActionButtons()
{
    if (!refreshButton_) {
        return;
    }
    const bool hasSelection = !errorState_ && selectedVersionId() > 0;
    const bool hasVersions = !errorState_ && !versions_.isEmpty();
    refreshButton_->setEnabled(true);
    restoreButton_->setEnabled(hasSelection && currentLoaded_);
    deleteButton_->setEnabled(hasSelection);
    clearButton_->setEnabled(hasVersions);
    closeButton_->setEnabled(true);
}

void HistoryDialog::setStatusMessage(const QString& message, bool error)
{
    if (!statusLabel_) {
        return;
    }
    const bool visible = !message.trimmed().isEmpty();
    statusLabel_->setText(message);
    statusLabel_->setVisible(visible);
    const QString tone = visible ? (error ? QStringLiteral("error") : QStringLiteral("info"))
                                 : QString();
    if (statusLabel_->property("tone").toString() != tone) {
        statusLabel_->setProperty("tone", tone);
        statusLabel_->style()->unpolish(statusLabel_);
        statusLabel_->style()->polish(statusLabel_);
    }
}

void HistoryDialog::updateSelectedVersion()
{
    if (errorState_ || listStack_->currentIndex() != kListPageIndex) {
        currentLoaded_ = false;
        if (preview_) {
            preview_->clear();
            preview_->setPlaceholderText(QStringLiteral("选择左侧版本查看内容预览"));
        }
        if (previewMetaLabel_) {
            previewMetaLabel_->setText(QStringLiteral("未选择版本"));
        }
        updateActionButtons();
        return;
    }
    const qint64 id = selectedVersionId();
    if (id <= 0 || !store_) {
        currentLoaded_ = false;
        preview_->clear();
        preview_->setPlaceholderText(QStringLiteral("选择左侧版本查看内容预览"));
        previewMetaLabel_->setText(QStringLiteral("未选择版本"));
        previewMetaLabel_->setToolTip(QString());
        updateActionButtons();
        return;
    }
    HistoryVersion version;
    QString error;
    if (!store_->readVersion(id, &version, &error)) {
        currentLoaded_ = false;
        preview_->clear();
        preview_->setPlaceholderText(QStringLiteral("读取版本内容失败"));
        previewMetaLabel_->setText(QStringLiteral("读取失败"));
        previewMetaLabel_->setToolTip(error);
        setStatusMessage(error.isEmpty() ? QStringLiteral("读取历史版本失败") : error, true);
        updateActionButtons();
        return;
    }
    currentVersion_ = version;
    currentLoaded_ = true;
    preview_->setPlainText(version.content);
    preview_->moveCursor(QTextCursor::Start);
    if (preview_->verticalScrollBar()) {
        preview_->verticalScrollBar()->setValue(0);
    }
    const QString timeText = formatTimestamp(version.createdAtMs);
    const QString sizeText = formatByteSize(version.sizeBytes);
    const QString labelText = version.label.trimmed().isEmpty()
        ? QStringLiteral("未命名快照")
        : version.label.trimmed();
    previewMetaLabel_->setText(QStringLiteral("%1 · %2 · %3")
                                   .arg(timeText)
                                   .arg(sizeText)
                                   .arg(labelText));
    previewMetaLabel_->setToolTip(QStringLiteral("SHA-256：%1").arg(version.contentHash));
    setStatusMessage(QString());
    updateActionButtons();
}

void HistoryDialog::showMessageState(bool error, const QString& title, const QString& detail)
{
    errorState_ = error;
    currentLoaded_ = false;
    {
        QSignalBlocker blocker(list_);
        list_->clear();
    }
    if (emptyLabel_) {
        emptyLabel_->setText(title);
    }
    if (emptyDetailLabel_) {
        emptyDetailLabel_->setText(detail);
        const QString tone = error ? QStringLiteral("error") : QString();
        if (emptyDetailLabel_->property("tone").toString() != tone) {
            emptyDetailLabel_->setProperty("tone", tone);
            emptyDetailLabel_->style()->unpolish(emptyDetailLabel_);
            emptyDetailLabel_->style()->polish(emptyDetailLabel_);
        }
    }
    if (emptyLabel_ && emptyDetailLabel_) {
        emptyLabel_->setAccessibleName(title);
        emptyDetailLabel_->setAccessibleDescription(detail);
    }
    listStack_->setCurrentIndex(kEmptyPageIndex);
    preview_->clear();
    preview_->setPlaceholderText(error ? QStringLiteral("历史版本不可用")
                                       : QStringLiteral("选择左侧版本查看内容预览"));
    previewMetaLabel_->setText(error ? QStringLiteral("不可用") : QStringLiteral("未选择版本"));
    previewMetaLabel_->setToolTip(QString());
    updateHeader();
    updateActionButtons();
    updateIcons();
}

void HistoryDialog::refresh()
{
    const qint64 keepId = selectedVersionId();
    versions_.clear();
    currentLoaded_ = false;
    currentVersion_ = HistoryVersion();
    errorState_ = false;
    setStatusMessage(QString());

    if (documentPath_.isEmpty()) {
        showMessageState(false,
                         QStringLiteral("暂无历史版本，保存文档后自动记录"),
                         QStringLiteral("当前文档尚未保存，保存文件后会自动创建历史版本。"));
        return;
    }
    if (!store_) {
        showMessageState(true,
                         QStringLiteral("无法读取历史版本"),
                         QStringLiteral("历史版本存储不可用"));
        return;
    }
    if (!store_->isOpen()) {
        QString openError;
        if (!store_->open(&openError)) {
            showMessageState(true,
                             QStringLiteral("无法读取历史版本"),
                             openError.isEmpty() ? QStringLiteral("打开历史版本数据库失败")
                                                 : openError);
            return;
        }
    }
    QString error;
    versions_ = store_->versions(documentPath_, 0, &error);
    if (!error.isEmpty()) {
        versions_.clear();
        showMessageState(true, QStringLiteral("无法读取历史版本"), error);
        return;
    }
    if (versions_.isEmpty()) {
        showMessageState(false,
                         QStringLiteral("暂无历史版本，保存文档后自动记录"),
                         QStringLiteral("保存文档时会自动记录快照，可随时恢复历史内容。"));
        return;
    }

    errorState_ = false;
    listStack_->setCurrentIndex(kListPageIndex);
    {
        QSignalBlocker blocker(list_);
        list_->clear();
        int targetRow = 0;
        for (int i = 0; i < versions_.size(); ++i) {
            const HistoryVersion& version = versions_.at(i);
            auto* item = new QListWidgetItem();
            const QString timeText = formatTimestamp(version.createdAtMs);
            const QString sizeText = formatByteSize(version.sizeBytes);
            const QString shortHash = version.contentHash.left(8);
            const QString trimmedLabel = version.label.trimmed();
            const QString labelOrFallback = trimmedLabel.isEmpty()
                ? QStringLiteral("未命名快照")
                : trimmedLabel;
            item->setData(kIdRole, version.id);
            item->setData(kTimestampRole, version.createdAtMs);
            item->setData(kLabelRole, trimmedLabel);
            item->setData(kHashRole, version.contentHash);
            item->setData(kSizeRole, version.sizeBytes);
            item->setData(kTimeTextRole, timeText);
            item->setData(kSizeTextRole, sizeText);
            item->setText(QStringLiteral("%1\n%2 · %3 · %4")
                              .arg(timeText)
                              .arg(labelOrFallback)
                              .arg(sizeText)
                              .arg(shortHash));
            item->setToolTip(QStringLiteral("时间：%1\n大小：%2\n标签：%3\nSHA-256：%4")
                                 .arg(timeText)
                                 .arg(sizeText)
                                 .arg(labelOrFallback)
                                 .arg(version.contentHash));
            item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            list_->addItem(item);
            if (version.id == keepId) {
                targetRow = i;
            }
        }
        list_->setCurrentRow(targetRow);
    }
    updateHeader();
    if (emptyLabel_) {
        emptyLabel_->setAccessibleName(QString());
    }
    updateSelectedVersion();
    updateIcons();
}

QString HistoryDialog::documentPath() const
{
    return documentPath_;
}

qint64 HistoryDialog::selectedVersionId() const
{
    if (!list_ || !listStack_ || listStack_->currentIndex() != kListPageIndex) {
        return 0;
    }
    QListWidgetItem* item = list_->currentItem();
    if (!item) {
        return 0;
    }
    return item->data(kIdRole).toLongLong();
}

bool HistoryDialog::restoreVersion(qint64 versionId)
{
    if (versionId <= 0) {
        setStatusMessage(QStringLiteral("请先选择要恢复的历史版本"), true);
        return false;
    }
    if (!store_) {
        setStatusMessage(QStringLiteral("历史版本存储不可用"), true);
        return false;
    }
    QString content;
    QString error;
    if (!store_->restore(versionId, &content, &error)) {
        setStatusMessage(error.isEmpty() ? QStringLiteral("读取历史版本失败") : error, true);
        return false;
    }
    emit restoreRequested(versionId, content);
    return true;
}

bool HistoryDialog::deleteVersion(qint64 versionId, bool confirm)
{
    if (versionId <= 0) {
        setStatusMessage(QStringLiteral("请先选择要删除的历史版本"), true);
        return false;
    }
    if (!store_) {
        setStatusMessage(QStringLiteral("历史版本存储不可用"), true);
        return false;
    }
    if (confirm) {
        QString timeText;
        for (const HistoryVersion& version : versions_) {
            if (version.id == versionId) {
                timeText = formatTimestamp(version.createdAtMs);
                break;
            }
        }
        const QString text = timeText.isEmpty()
            ? QStringLiteral("确定删除该历史版本吗？此操作不可撤销。")
            : QStringLiteral("确定删除 %1 的历史版本吗？此操作不可撤销。").arg(timeText);
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            QStringLiteral("删除历史版本"),
            text,
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return false;
        }
    }
    QString error;
    if (!store_->removeVersion(versionId, &error)) {
        setStatusMessage(error.isEmpty() ? QStringLiteral("删除历史版本失败") : error, true);
        return false;
    }
    refresh();
    setStatusMessage(QStringLiteral("已删除该历史版本"), false);
    return true;
}

int HistoryDialog::clearHistory(bool confirm)
{
    if (!store_) {
        setStatusMessage(QStringLiteral("历史版本存储不可用"), true);
        return -1;
    }
    if (documentPath_.isEmpty()) {
        setStatusMessage(QStringLiteral("文档路径为空，无法清空历史版本"), true);
        return -1;
    }
    if (confirm) {
        const int count = versions_.size();
        const QString text = count > 0
            ? QStringLiteral("确定清空该文档的全部 %1 个历史版本吗？此操作不可撤销。").arg(count)
            : QStringLiteral("确定清空该文档的全部历史版本吗？此操作不可撤销。");
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            QStringLiteral("清空历史版本"),
            text,
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return 0;
        }
    }
    if (!store_->isOpen()) {
        QString openError;
        if (!store_->open(&openError)) {
            setStatusMessage(openError.isEmpty() ? QStringLiteral("打开历史版本数据库失败") : openError,
                             true);
            return -1;
        }
    }
    QString error;
    const int removed = store_->clearDocument(documentPath_, &error);
    if (removed < 0) {
        setStatusMessage(error.isEmpty() ? QStringLiteral("清空历史版本失败") : error, true);
        return -1;
    }
    refresh();
    setStatusMessage(QStringLiteral("已清空 %1 个历史版本").arg(removed), false);
    return removed;
}

void HistoryDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        if (!applyingStyle_) {
            applyColors();
        }
    }
}

void HistoryDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    // 首次显示前已 setTheme 时，隐藏状态下的 polish 可能未刷新列表视口等滚动区域背景；
    // 可见后再次应用样式（含子控件）保证暗色主题列表/预览面板底色一致。
    if (hasTheme_) {
        if (QStyle* s = style()) {
            s->unpolish(this);
            s->polish(this);
        }
        const QList<QWidget*> children = findChildren<QWidget*>();
        for (QWidget* child : children) {
            if (QStyle* childStyle = child->style()) {
                childStyle->unpolish(child);
                childStyle->polish(child);
            }
        }
        update();
    }
    updateIcons();
    if (listStack_ && listStack_->currentIndex() == kListPageIndex && list_ && list_->count() > 0) {
        list_->setFocus(Qt::OtherFocusReason);
    } else if (refreshButton_) {
        refreshButton_->setFocus(Qt::OtherFocusReason);
    }
}

} // namespace qingmo
