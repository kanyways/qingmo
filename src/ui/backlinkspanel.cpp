// QingMo - 侧栏反向链接面板实现
#include "ui/backlinkspanel.h"

#include "theme.h"
#include "ui/appicons.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStringList>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTextOption>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <functional>

namespace qingmo {

namespace {

/** 同一条目重复激活的去重时间窗口（毫秒）。 */
constexpr qint64 kActivationDedupeMs = 150;

/** 条目在 data(0, Qt::UserRole + 2) 中保存的类型。 */
enum ItemKind {
    KindGroup = 0,
    KindBacklink = 1,
    KindOutlink = 2,
    KindUnresolved = 3,
    KindTag = 4,
    KindPlaceholder = 5
};

/** 条目类型在 data 中的角色（Qt::UserRole 存 path/target，UserRole+1 存 line/heading）。 */
constexpr int kKindRole = Qt::UserRole + 2;
/** 反向链接条目绘制内边距（px）。 */
constexpr int kBacklinkPaddingH = 4;
constexpr int kBacklinkPaddingV = 6;

/**
 * 链接树：兜底处理无前置按下的鼠标双击，键盘 Enter 仍走 itemActivated。
 */
class BacklinksTree : public QTreeWidget
{
public:
    using DoubleClickHandler = std::function<bool(QTreeWidgetItem*)>;

    explicit BacklinksTree(QWidget* parent = nullptr)
        : QTreeWidget(parent)
    {
    }

    void setDoubleClickHandler(DoubleClickHandler handler)
    {
        doubleClickHandler_ = std::move(handler);
    }

    void setResizeHandler(std::function<void()> handler)
    {
        resizeHandler_ = std::move(handler);
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QTreeWidget::resizeEvent(event);
        if (resizeHandler_) {
            resizeHandler_();
        }
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (doubleClickHandler_) {
            QTreeWidgetItem* item = itemAt(event->pos());
            if (item && doubleClickHandler_(item)) {
                event->accept();
                return;
            }
        }
        QTreeWidget::mouseDoubleClickEvent(event);
    }

private:
    DoubleClickHandler doubleClickHandler_;
    std::function<void()> resizeHandler_;
};

/** 计算指定宽度下自动换行文本的高度（px）；支持 \n 分段与长词/长 URL 任意断行。 */
int wrappedTextHeight(const QFont& font, const QString& text, int width)
{
    const QFontMetrics fm(font);
    const int safeWidth = qMax(16, width);
    int total = 0;
    const QStringList paragraphs = text.split(QLatin1Char('\n'));
    for (const QString& paragraph : paragraphs) {
        if (paragraph.isEmpty()) {
            total += fm.lineSpacing();
            continue;
        }
        QTextLayout layout(paragraph, font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        qreal y = 0.0;
        while (true) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) {
                break;
            }
            line.setLineWidth(safeWidth);
            line.setPosition(QPointF(0.0, y));
            y += line.height();
        }
        layout.endLayout();
        total += qMax(fm.lineSpacing(), qRound(y));
    }
    return qMax(fm.lineSpacing(), total);
}

/**
 * 链接树条目委托：反向链接条目按可用宽度自动换行并计算自适应行高，
 * 其他条目（分组/占位/出链/标签）沿用默认绘制。
 */
class BacklinksItemDelegate : public QStyledItemDelegate
{
public:
    explicit BacklinksItemDelegate(QObject* parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (index.data(kKindRole).toInt() != KindBacklink) {
            return QStyledItemDelegate::sizeHint(option, index);
        }
        const QString text = index.data(Qt::DisplayRole).toString();
        int width = option.rect.width();
        if (width <= 0) {
            if (const auto* view = qobject_cast<const QAbstractItemView*>(option.widget)) {
                width = view->viewport()->width() - 12;
            }
        }
        if (width <= 0) {
            width = 240;
        }
        const int textWidth = qMax(32, width - 2 * kBacklinkPaddingH);
        const int height = wrappedTextHeight(option.font, text, textWidth) + 2 * kBacklinkPaddingV;
        return QSize(width, qMax(28, height));
    }

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        if (index.data(kKindRole).toInt() != KindBacklink) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        const QString text = opt.text;
        opt.text.clear();
        const QWidget* widget = opt.widget;
        QStyle* style = widget ? widget->style() : QApplication::style();
        // 先由样式表绘制悬停/选中背景与圆角，再自行排版多行文本。
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);

        QColor color = opt.palette.color(QPalette::Text);
        if (!color.isValid()) {
            color = opt.palette.color(QPalette::WindowText);
        }
        if (!color.isValid()) {
            color = QColor(Qt::black);
        }
        const QRect textRect = opt.rect.adjusted(kBacklinkPaddingH, kBacklinkPaddingV,
                                                 -kBacklinkPaddingH, -kBacklinkPaddingV);
        const int textWidth = qMax(16, textRect.width());
        const QFontMetrics fm(opt.font);
        qreal y = textRect.top();
        const QStringList paragraphs = text.split(QLatin1Char('\n'));
        painter->save();
        for (const QString& paragraph : paragraphs) {
            if (paragraph.isEmpty()) {
                y += fm.lineSpacing();
                continue;
            }
            QTextLayout layout(paragraph, opt.font);
            QTextOption textOption;
            textOption.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(textOption);
            QTextCharFormat format;
            format.setForeground(color);
            QTextLayout::FormatRange range;
            range.start = 0;
            range.length = paragraph.size();
            range.format = format;
            layout.setFormats(QVector<QTextLayout::FormatRange>{range});
            layout.beginLayout();
            qreal lineY = 0.0;
            while (true) {
                QTextLine line = layout.createLine();
                if (!line.isValid()) {
                    break;
                }
                line.setLineWidth(textWidth);
                line.setPosition(QPointF(0.0, lineY));
                lineY += line.height();
            }
            layout.endLayout();
            layout.draw(painter, QPointF(textRect.left(), y));
            y += qMax(qreal(fm.lineSpacing()), lineY);
        }
        painter->restore();
    }
};

/** 查找反向链接列表；路径不一致时按 cleanPath / 绝对路径兜底匹配。 */
const QVector<Backlink>* findBacklinks(const WorkspaceSnapshot& snapshot, const QString& path)
{
    if (path.isEmpty()) {
        return nullptr;
    }

    auto it = snapshot.backlinks.constFind(path);
    if (it != snapshot.backlinks.constEnd()) {
        return &it.value();
    }

    const QString cleaned = QDir::cleanPath(path);
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    it = snapshot.backlinks.constFind(cleaned);
    if (it != snapshot.backlinks.constEnd()) {
        return &it.value();
    }
    it = snapshot.backlinks.constFind(absolute);
    if (it != snapshot.backlinks.constEnd()) {
        return &it.value();
    }

    for (auto i = snapshot.backlinks.constBegin(); i != snapshot.backlinks.constEnd(); ++i) {
        const QString key = QDir::cleanPath(i.key());
        if (key == cleaned || key == absolute) {
            return &i.value();
        }
    }
    return nullptr;
}

/** 查找当前笔记元数据；路径不一致时按 cleanPath / 绝对路径兜底匹配。 */
const NoteMeta* findNote(const WorkspaceSnapshot& snapshot, const QString& path)
{
    if (path.isEmpty()) {
        return nullptr;
    }

    auto it = snapshot.notes.constFind(path);
    if (it != snapshot.notes.constEnd()) {
        return &it.value();
    }

    const QString cleaned = QDir::cleanPath(path);
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    it = snapshot.notes.constFind(cleaned);
    if (it != snapshot.notes.constEnd()) {
        return &it.value();
    }
    it = snapshot.notes.constFind(absolute);
    if (it != snapshot.notes.constEnd()) {
        return &it.value();
    }

    for (auto i = snapshot.notes.constBegin(); i != snapshot.notes.constEnd(); ++i) {
        const QString key = QDir::cleanPath(i.key());
        if (key == cleaned || key == absolute) {
            return &i.value();
        }
    }
    return nullptr;
}

/**
 * 简单判断链接目标是否已解析：notes 中存在标题或文件名（去扩展名）忽略大小写等于 target。
 * 面板不依赖 WorkspaceIndex，因此按契约约定做轻量匹配。
 */
bool isTargetResolved(const WorkspaceSnapshot& snapshot, const QString& target)
{
    QString normalized = target.trimmed();
    if (normalized.isEmpty()) {
        return false;
    }
    // 去掉常见 Markdown 扩展名，兼容 [[note.md]] / [[dir/note.md]] 形式
    const QStringList suffixes = {QStringLiteral(".markdown"), QStringLiteral(".mdown"),
                                  QStringLiteral(".mkd"), QStringLiteral(".md")};
    for (const QString& suffix : suffixes) {
        if (normalized.endsWith(suffix, Qt::CaseInsensitive)) {
            normalized.chop(suffix.size());
            break;
        }
    }
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (normalized.startsWith(QStringLiteral("./"))) {
        normalized = normalized.mid(2);
    }
    if (normalized.isEmpty()) {
        return false;
    }
    const QString normalizedClean = QDir::cleanPath(normalized);
    const QString rootClean = QDir::cleanPath(snapshot.root);

    for (auto it = snapshot.notes.constBegin(); it != snapshot.notes.constEnd(); ++it) {
        const NoteMeta& meta = it.value();
        if (!meta.title.isEmpty()
            && QString::compare(meta.title.trimmed(), normalized, Qt::CaseInsensitive) == 0) {
            return true;
        }
        const QFileInfo keyInfo(it.key());
        if (!keyInfo.completeBaseName().isEmpty()
            && QString::compare(keyInfo.completeBaseName(), normalizedClean,
                                Qt::CaseInsensitive) == 0) {
            return true;
        }
        if (!meta.path.isEmpty() && meta.path != it.key()) {
            const QString pathStem = QFileInfo(meta.path).completeBaseName();
            if (!pathStem.isEmpty()
                && QString::compare(pathStem, normalizedClean, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
        if (!rootClean.isEmpty()) {
            const QString rel = QDir::cleanPath(QDir(rootClean).relativeFilePath(it.key()));
            const QString relStem = rel.left(rel.size() - keyInfo.suffix().size() - 1);
            if (QString::compare(rel, normalizedClean, Qt::CaseInsensitive) == 0
                || QString::compare(relStem, normalizedClean, Qt::CaseInsensitive) == 0
                || rel.startsWith(normalizedClean + QLatin1Char('/'), Qt::CaseInsensitive)) {
                return true;
            }
        }
    }
    return false;
}

/** 构造链接显示文本：优先使用原始 [[...]] 文本，否则按 target#heading 拼装。 */
QString wikiLinkLabel(const WikiLink& link)
{
    const QString raw = link.raw.trimmed();
    if (!raw.isEmpty()) {
        return raw.startsWith(QStringLiteral("[["))
            ? raw
            : QStringLiteral("[[%1]]").arg(raw);
    }
    QString targetText = link.target;
    if (!link.heading.isEmpty()) {
        targetText += QStringLiteral("#") + link.heading;
    }
    return QStringLiteral("[[%1]]").arg(targetText);
}

/**
 * 取当前调色板的前景/背景色，混合后确保与背景对比度达到 minRatio。
 * 用于分组标题、占位提示等弱化文本，避免半透明叠加导致深色主题下不可读。
 */
QColor readableMutedColor(const QWidget* widget, qreal backgroundWeight, qreal minRatio = 4.5)
{
    QColor fg = widget ? widget->palette().color(QPalette::WindowText) : QColor(Qt::black);
    if (!fg.isValid()) {
        fg = widget ? widget->palette().color(QPalette::Text) : QColor(Qt::black);
    }
    if (!fg.isValid()) {
        fg = QColor(Qt::black);
    }
    QColor bg = widget ? widget->palette().color(QPalette::Base) : QColor(Qt::white);
    if (!bg.isValid()) {
        bg = widget ? widget->palette().color(QPalette::Window) : QColor(Qt::white);
    }
    if (!bg.isValid()) {
        bg = QColor(Qt::white);
    }
    const qreal weight = qBound<qreal>(0.0, backgroundWeight, 1.0);
    const QColor mixed(qRound(fg.red() * (1.0 - weight) + bg.red() * weight),
                       qRound(fg.green() * (1.0 - weight) + bg.green() * weight),
                       qRound(fg.blue() * (1.0 - weight) + bg.blue() * weight),
                       255);
    return ensureContrast(mixed, bg, minRatio);
}

/** 添加只读占位子条目，使用更柔和的斜体与次级文字色。 */
void addPlaceholder(QTreeWidgetItem* parent, const QString& text, const QFont& italicFont,
                    const QColor& color)
{
    auto* item = new QTreeWidgetItem(parent);
    item->setText(0, text);
    item->setData(0, kKindRole, static_cast<int>(KindPlaceholder));
    item->setFlags(Qt::ItemIsEnabled);
    item->setFont(0, italicFont);
    item->setForeground(0, QBrush(color));
    item->setSizeHint(0, QSize(120, 24));
}

} // namespace

BacklinksPanel::BacklinksPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("BacklinksPanel"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(8, 6, 8, 6);
    rootLayout->setSpacing(6);

    auto* tree = new BacklinksTree(this);
    tree_ = tree;
    tree->setDoubleClickHandler([this](QTreeWidgetItem* item) {
        return activateItem(item);
    });
    tree->setResizeHandler([this]() {
        if (tree_) {
            tree_->doItemsLayout();
        }
    });
    tree->setItemDelegate(new BacklinksItemDelegate(tree));
    tree->setObjectName(QStringLiteral("BacklinksTree"));
    tree->setHeaderHidden(true);
    tree->setColumnCount(1);
    tree->setRootIsDecorated(true);
    tree->setUniformRowHeights(false);
    tree->setWordWrap(true);
    tree->setIndentation(12);
    tree->setIconSize(QSize(14, 14));
    tree->setTextElideMode(Qt::ElideRight);
    tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rootLayout->addWidget(tree_, 1);

    connect(tree_, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem* item, int) { activateItem(item); });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) { activateItem(item); });
    connect(tree_, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem* item, int) { activateItem(item); });

    setSnapshot(nullptr, QString());
}

void BacklinksPanel::setSnapshot(const WorkspaceSnapshot* snapshot, const QString& currentFilePath)
{
    tree_->clear();
    lastActivatedItem_ = nullptr;
    lastActivatedAtMs_ = 0;

    const QColor groupColor = readableMutedColor(tree_, 0.35);
    const QColor groupIconColor = readableMutedColor(tree_, 0.28);
    const QColor placeholderColor = readableMutedColor(tree_, 0.35);
    QFont placeholderFont = tree_->font();
    placeholderFont.setItalic(true);

    if (!snapshot) {
        auto* emptyItem = new QTreeWidgetItem(tree_);
        emptyItem->setText(0, QStringLiteral("暂无笔记数据"));
        emptyItem->setData(0, kKindRole, static_cast<int>(KindPlaceholder));
        emptyItem->setFlags(Qt::ItemIsEnabled);
        emptyItem->setFont(0, placeholderFont);
        emptyItem->setForeground(0, QBrush(placeholderColor));
        emptyItem->setTextAlignment(0, Qt::AlignCenter);
        emptyItem->setSizeHint(0, QSize(120, 48));
        return;
    }

    const NoteMeta* note = findNote(*snapshot, currentFilePath);
    const QVector<Backlink>* backlinks = findBacklinks(*snapshot, currentFilePath);
    const QVector<WikiLink> links = note ? note->links : QVector<WikiLink>();
    const QStringList tags = note ? note->tags : QStringList();

    QVector<WikiLink> unresolvedLinks;
    for (const WikiLink& link : links) {
        if (!isTargetResolved(*snapshot, link.target)) {
            unresolvedLinks.append(link);
        }
    }

    tree_->setUpdatesEnabled(false);

    // 1. 反向链接
    QTreeWidgetItem* backlinkGroup =
        addGroup(QStringLiteral("反向链接 (%1)").arg(backlinks ? backlinks->size() : 0));
    backlinkGroup->setIcon(0, makeAppIcon(AppIcon::Backlinks, groupIconColor));
    backlinkGroup->setForeground(0, QBrush(groupColor));
    if (!backlinks || backlinks->isEmpty()) {
        addPlaceholder(backlinkGroup, QStringLiteral("无反向链接"), placeholderFont, placeholderColor);
    } else {
        for (const Backlink& backlink : *backlinks) {
            auto* item = new QTreeWidgetItem(backlinkGroup);
            const QString fileName = QFileInfo(backlink.fromPath).fileName();
            const QString displayName = fileName.isEmpty() ? backlink.fromPath : fileName;
            const int displayLine = backlink.line + 1;
            QString text = QStringLiteral("%1:%2").arg(displayName).arg(displayLine);
            const QString context = backlink.context.trimmed();
            if (!context.isEmpty()) {
                text += QStringLiteral("\n") + context;
            }
            item->setText(0, text);
            item->setData(0, Qt::UserRole, backlink.fromPath);
            item->setData(0, Qt::UserRole + 1, backlink.line);
            item->setData(0, kKindRole, static_cast<int>(KindBacklink));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);

            QString toolTip = QStringLiteral("%1:%2").arg(backlink.fromPath).arg(displayLine);
            const QString lineText = !backlink.context.isEmpty() ? backlink.context : backlink.raw;
            if (!lineText.isEmpty()) {
                toolTip += QStringLiteral("\n") + lineText;
            }
            item->setToolTip(0, toolTip);
        }
    }

    // 2. 出链
    QTreeWidgetItem* outlinkGroup =
        addGroup(QStringLiteral("出链 (%1)").arg(links.size()));
    outlinkGroup->setIcon(0, makeAppIcon(AppIcon::Export, groupIconColor));
    outlinkGroup->setForeground(0, QBrush(groupColor));
    if (links.isEmpty()) {
        addPlaceholder(outlinkGroup, QStringLiteral("无出链"), placeholderFont, placeholderColor);
    } else {
        for (const WikiLink& link : links) {
            auto* item = new QTreeWidgetItem(outlinkGroup);
            item->setText(0, wikiLinkLabel(link));
            item->setData(0, Qt::UserRole, link.target);
            item->setData(0, Qt::UserRole + 1, link.heading);
            item->setData(0, kKindRole, static_cast<int>(KindOutlink));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);

            QStringList tipLines;
            QString targetWithHeading = link.target;
            if (!link.heading.isEmpty()) {
                targetWithHeading += QStringLiteral("#") + link.heading;
            }
            tipLines << targetWithHeading;
            if (!link.alias.isEmpty()) {
                tipLines << QStringLiteral("别名：%1").arg(link.alias);
            }
            if (link.line >= 0) {
                tipLines << QStringLiteral("第 %1 行").arg(link.line + 1);
            }
            item->setToolTip(0, tipLines.join(QStringLiteral("\n")));
        }
    }

    // 3. 未解析链接
    QTreeWidgetItem* unresolvedGroup =
        addGroup(QStringLiteral("未解析 (%1)").arg(unresolvedLinks.size()));
    unresolvedGroup->setIcon(0, makeAppIcon(AppIcon::Search, groupIconColor));
    unresolvedGroup->setForeground(0, QBrush(groupColor));
    if (unresolvedLinks.isEmpty()) {
        addPlaceholder(unresolvedGroup, QStringLiteral("无未解析链接"), placeholderFont, placeholderColor);
    } else {
        for (const WikiLink& link : unresolvedLinks) {
            auto* item = new QTreeWidgetItem(unresolvedGroup);
            item->setText(0, wikiLinkLabel(link));
            item->setData(0, Qt::UserRole, link.target);
            item->setData(0, Qt::UserRole + 1, link.heading);
            item->setData(0, kKindRole, static_cast<int>(KindUnresolved));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);

            QString toolTip = QStringLiteral("未解析目标：%1").arg(link.target);
            if (!link.heading.isEmpty()) {
                toolTip += QStringLiteral("#") + link.heading;
            }
            if (!link.raw.isEmpty()) {
                toolTip += QStringLiteral("\n") + link.raw;
            }
            item->setToolTip(0, toolTip);
        }
    }

    // 4. 标签（当前笔记标签）
    QTreeWidgetItem* tagGroup = addGroup(QStringLiteral("标签"));
    tagGroup->setIcon(0, makeAppIcon(AppIcon::Tag, groupIconColor));
    tagGroup->setForeground(0, QBrush(groupColor));
    if (tags.isEmpty()) {
        addPlaceholder(tagGroup, QStringLiteral("无标签"), placeholderFont, placeholderColor);
    } else {
        for (const QString& tag : tags) {
            auto* item = new QTreeWidgetItem(tagGroup);
            item->setText(0, tag);
            item->setData(0, kKindRole, static_cast<int>(KindTag));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            item->setToolTip(0, QStringLiteral("标签：%1").arg(tag));
        }
    }

    tree_->expandAll();
    tree_->setUpdatesEnabled(true);
    tree_->doItemsLayout();
}

void BacklinksPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    applyMutedColors();
}

void BacklinksPanel::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        applyMutedColors();
    }
}

void BacklinksPanel::applyMutedColors()
{
    if (!tree_) {
        return;
    }
    const QColor groupColor = readableMutedColor(tree_, 0.35);
    const QColor placeholderColor = readableMutedColor(tree_, 0.35);
    auto restyle = [&](auto&& self, QTreeWidgetItem* item) -> void {
        if (!item) {
            return;
        }
        const int kind = item->data(0, kKindRole).toInt();
        if (kind == KindGroup) {
            item->setForeground(0, QBrush(groupColor));
        } else if (kind == KindPlaceholder) {
            item->setForeground(0, QBrush(placeholderColor));
        }
        for (int i = 0; i < item->childCount(); ++i) {
            self(self, item->child(i));
        }
    };
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        restyle(restyle, tree_->topLevelItem(i));
    }
}

bool BacklinksPanel::activateItem(QTreeWidgetItem* item)
{
    if (!item) {
        return false;
    }

    const int kind = item->data(0, kKindRole).toInt();
    if (kind != KindBacklink && kind != KindOutlink && kind != KindUnresolved) {
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (lastActivatedItem_ == item && now - lastActivatedAtMs_ < kActivationDedupeMs) {
        return true;
    }
    lastActivatedItem_ = item;
    lastActivatedAtMs_ = now;

    if (kind == KindBacklink) {
        emit locationActivated(item->data(0, Qt::UserRole).toString(),
                               item->data(0, Qt::UserRole + 1).toInt());
    } else {
        emit wikiTargetActivated(item->data(0, Qt::UserRole).toString(),
                                 item->data(0, Qt::UserRole + 1).toString());
    }
    return true;
}

QTreeWidgetItem* BacklinksPanel::addGroup(const QString& title)
{
    auto* item = new QTreeWidgetItem(tree_);
    item->setText(0, title);
    item->setData(0, kKindRole, static_cast<int>(KindGroup));
    item->setFlags(Qt::ItemIsEnabled);
    QFont font = tree_->font();
    font.setBold(true);
    item->setFont(0, font);
    item->setSizeHint(0, QSize(120, 30));
    return item;
}

} // namespace qingmo
