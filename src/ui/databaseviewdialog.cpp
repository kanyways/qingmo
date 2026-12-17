// QingMo - 知识库数据库视图对话框实现
#include "ui/databaseviewdialog.h"

#include "knowledge/databaseviewstore.h"
#include "theme.h"
#include "ui/appicons.h"

#include <QAbstractItemView>
#include <QAction>
#include <QBrush>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPalette>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QStyle>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace qingmo {

namespace {

/** 固定列数量：标题 / 标签 / 字数 / 修改时间 / 反链数 / 路径。 */
constexpr int kFixedColumnCount = 6;
/** 自定义 front matter 列最多追加数量。 */
constexpr int kMaxCustomColumns = 8;
/** 排序值存放角色（数值列存 qlonglong，文本列存 QString）。 */
constexpr int kSortRole = Qt::UserRole + 1;
/** 笔记行类型标记角色。 */
constexpr int kKindRole = Qt::UserRole + 2;
/** 同一行重复激活的去重时间窗口（毫秒）。 */
constexpr qint64 kActivationDedupeMs = 150;
/** 内置默认视图名称。 */
const char* const kBuiltInViewName = "全部笔记";

/** 笔记行类型标记。 */
enum ItemKind {
    KindNote = 1,
    KindPlaceholder = 2
};

/**
 * 临时置位布尔标记并在析构时恢复原值，用于抑制程序化界面更新触发的脏标记。
 */
class ScopedBoolFlag
{
public:
    explicit ScopedBoolFlag(bool& flag)
        : flag_(flag), previous_(flag)
    {
        flag_ = true;
    }
    ~ScopedBoolFlag()
    {
        flag_ = previous_;
    }

private:
    bool& flag_;
    bool previous_;
};

/**
 * 数据库表格：兜底处理无前置按下的鼠标双击，键盘 Enter 仍走 itemActivated。
 */
class DatabaseTree : public QTreeWidget
{
public:
    using DoubleClickHandler = std::function<bool(QTreeWidgetItem*)>;

    explicit DatabaseTree(QWidget* parent = nullptr)
        : QTreeWidget(parent)
    {
    }

    void setDoubleClickHandler(DoubleClickHandler handler)
    {
        doubleClickHandler_ = std::move(handler);
    }

protected:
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
};

/**
 * 笔记表格条目：按列排序时读取 kSortRole 中的排序值，
 * 使字数、修改时间、反链数按数值排序，文本按忽略大小写字典序排序。
 */
class NoteTreeItem : public QTreeWidgetItem
{
public:
    explicit NoteTreeItem(QTreeWidget* parent)
        : QTreeWidgetItem(parent)
    {
    }

    bool operator<(const QTreeWidgetItem& other) const override
    {
        const QTreeWidget* view = treeWidget();
        const int column = view ? view->sortColumn() : 0;
        const QVariant left = data(column, kSortRole);
        const QVariant right = other.data(column, kSortRole);
        if (left.isValid() && right.isValid()) {
            if (left.type() == QVariant::LongLong && right.type() == QVariant::LongLong) {
                return left.toLongLong() < right.toLongLong();
            }
            if (left.type() == QVariant::String && right.type() == QVariant::String) {
                const QString leftText = left.toString();
                const QString rightText = right.toString();
                const int cmp = QString::compare(leftText, rightText, Qt::CaseInsensitive);
                if (cmp != 0) {
                    return cmp < 0;
                }
                return leftText < rightText;
            }
        }
        return QTreeWidgetItem::operator<(other);
    }
};

/** 取当前调色板文字色并附加透明度，用于图标与占位提示。 */
QColor paletteTextColor(const QWidget* widget, int alpha)
{
    QColor color = widget ? widget->palette().color(QPalette::WindowText) : QColor(Qt::black);
    if (!color.isValid()) {
        color = QColor(Qt::black);
    }
    color.setAlpha(qBound(0, alpha, 255));
    return color;
}

/** 取当前调色板文字色与背景色，混合后确保对比度达到 minRatio。 */
QColor readableMutedColor(const QWidget* widget, qreal backgroundWeight, qreal minRatio = 4.5)
{
    QColor fg = widget ? widget->palette().color(QPalette::Text) : QColor(Qt::black);
    if (!fg.isValid()) {
        fg = widget ? widget->palette().color(QPalette::WindowText) : QColor(Qt::black);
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

/** 取控件窗口背景色；无效时回退为白色。 */
QColor widgetWindowBackground(const QWidget* widget)
{
    QColor bg = widget ? widget->palette().color(QPalette::Window) : QColor(Qt::white);
    if (!bg.isValid()) {
        bg = widget ? widget->palette().color(QPalette::Base) : QColor(Qt::white);
    }
    if (!bg.isValid()) {
        bg = QColor(Qt::white);
    }
    return bg;
}

/** 取控件窗口文字色；无效时回退为黑色。 */
QColor widgetWindowTextColor(const QWidget* widget)
{
    QColor fg = widget ? widget->palette().color(QPalette::WindowText) : QColor(Qt::black);
    if (!fg.isValid()) {
        fg = widget ? widget->palette().color(QPalette::Text) : QColor(Qt::black);
    }
    if (!fg.isValid()) {
        fg = QColor(Qt::black);
    }
    return fg;
}

/** 取控件强调色；无效时回退为蓝色。 */
QColor widgetAccentColor(const QWidget* widget)
{
    QColor accent = widget ? widget->palette().color(QPalette::Highlight) : QColor(QStringLiteral("#2f6feb"));
    if (!accent.isValid()) {
        accent = QColor(QStringLiteral("#2f6feb"));
    }
    return accent;
}

/** 按 amount（0~1，color 所占比例）在 base 上混入 color。 */
QColor mixOverBase(const QColor& color, const QColor& base, qreal amount)
{
    const qreal weight = qBound<qreal>(0.0, amount, 1.0);
    return QColor(qRound(color.red() * weight + base.red() * (1.0 - weight)),
                  qRound(color.green() * weight + base.green() * (1.0 - weight)),
                  qRound(color.blue() * weight + base.blue() * (1.0 - weight)),
                  255);
}

/** 忽略大小写比较两个字符串，用于标签与字段名排序。 */
bool lessCaseInsensitive(const QString& left, const QString& right)
{
    const int cmp = QString::compare(left, right, Qt::CaseInsensitive);
    if (cmp != 0) {
        return cmp < 0;
    }
    return left < right;
}

/** 判断字符串列表是否包含指定列名（忽略大小写与首尾空白）。 */
bool containsColumnName(const QStringList& columns, const QString& name)
{
    const QString key = name.trimmed();
    for (const QString& column : columns) {
        if (column.trimmed().compare(key, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

/** 将字符串转换为可用作文件名的一段（替换非法字符并裁剪）。 */
QString sanitizeFileNameComponent(const QString& raw, const QString& fallback)
{
    QString result;
    result.reserve(raw.size());
    for (const QChar ch : raw) {
        const ushort code = ch.unicode();
        const bool invalid = code < 0x20
            || ch == QLatin1Char('/')
            || ch == QLatin1Char('\\')
            || ch == QLatin1Char(':')
            || ch == QLatin1Char('*')
            || ch == QLatin1Char('?')
            || ch == QLatin1Char('"')
            || ch == QLatin1Char('<')
            || ch == QLatin1Char('>')
            || ch == QLatin1Char('|');
        result.append(invalid ? QLatin1Char('_') : ch);
    }
    result = result.trimmed();
    while (result.endsWith(QLatin1Char('.')) || result.endsWith(QLatin1Char(' '))) {
        result.chop(1);
    }
    if (result.isEmpty()) {
        result = fallback;
    }
    if (result.size() > 100) {
        result = result.left(100);
    }
    return result;
}

/** RFC 4180 CSV 单元格转义：包含逗号/引号/换行时用双引号包裹并转义引号。 */
QString csvCell(const QString& value)
{
    const bool needsQuote = value.contains(QLatin1Char(','))
        || value.contains(QLatin1Char('"'))
        || value.contains(QLatin1Char('\n'))
        || value.contains(QLatin1Char('\r'));
    if (!needsQuote) {
        return value;
    }
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

/** Markdown GFM 管道表格单元格转义：换行转 <br>，竖线转义为 \|。 */
QString markdownCell(QString value)
{
    value.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    value.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    value.replace(QStringLiteral("\n"), QStringLiteral("<br>"));
    value.replace(QLatin1Char('|'), QStringLiteral("\\|"));
    return value;
}

/** 设置错误信息（error 可为空）。 */
void setErrorText(QString* error, const QString& message)
{
    if (error) {
        *error = message;
    }
}

/** 清空错误信息（error 可为空）。 */
void clearErrorText(QString* error)
{
    if (error) {
        error->clear();
    }
}

} // namespace

DatabaseViewDialog::DatabaseViewDialog(QWidget* parent)
    : DatabaseViewDialog(static_cast<DatabaseViewStore*>(nullptr), parent)
{
}

DatabaseViewDialog::DatabaseViewDialog(DatabaseViewStore* store, QWidget* parent)
    : QDialog(parent)
    , store_(store)
{
    if (!store_) {
        ownedStore_.reset(new DatabaseViewStore());
        store_ = ownedStore_.get();
    }
    buildUi();
    initializeViews();
}

DatabaseViewDialog::~DatabaseViewDialog()
{
    persistPendingChanges(nullptr);
}

void DatabaseViewDialog::buildUi()
{
    setObjectName(QStringLiteral("DatabaseViewDialog"));
    setWindowTitle(QStringLiteral("数据库视图"));
    resize(920, 560);
    setMinimumSize(640, 360);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(14, 14, 14, 14);
    rootLayout->setSpacing(10);

    auto* topLayout = new QHBoxLayout();
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(10);

    searchEdit_ = new QLineEdit(this);
    searchEdit_->setObjectName(QStringLiteral("DatabaseSearch"));
    searchEdit_->setPlaceholderText(QStringLiteral("搜索标题、路径、标签或字段…"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setToolTip(QStringLiteral("搜索标题、路径、标签或 front matter 字段"));
    searchEdit_->setAccessibleName(QStringLiteral("搜索笔记"));
    searchIconAction_ = searchEdit_->addAction(QIcon(), QLineEdit::LeadingPosition);
    topLayout->addWidget(searchEdit_, 1);

    tagFilter_ = new QComboBox(this);
    tagFilter_->setObjectName(QStringLiteral("DatabaseTagFilter"));
    tagFilter_->setMinimumWidth(150);
    tagFilter_->setMaximumWidth(210);
    tagFilter_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    tagFilter_->setMinimumContentsLength(8);
    tagFilter_->setToolTip(QStringLiteral("按标签筛选"));
    tagFilter_->setAccessibleName(QStringLiteral("按标签筛选"));
    tagFilter_->addItem(QStringLiteral("全部标签"), QString());
    topLayout->addWidget(tagFilter_);

    countLabel_ = new QLabel(this);
    countLabel_->setObjectName(QStringLiteral("DatabaseCountLabel"));
    countLabel_->setText(QStringLiteral("共 0 篇笔记"));
    countLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    countLabel_->setToolTip(QStringLiteral("当前筛选条件下显示的笔记数量"));
    topLayout->addWidget(countLabel_);

    rootLayout->addLayout(topLayout);

    // 第二行：视图选择、新视图名称与另存按钮
    auto* viewLayout = new QHBoxLayout();
    viewLayout->setContentsMargins(0, 0, 0, 0);
    viewLayout->setSpacing(8);

    auto* viewLabel = new QLabel(QStringLiteral("视图"), this);
    viewLabel->setObjectName(QStringLiteral("DatabaseViewLabel"));
    viewLabel->setToolTip(QStringLiteral("数据库视图配置"));
    viewLayout->addWidget(viewLabel);

    viewSelector_ = new QComboBox(this);
    viewSelector_->setObjectName(QStringLiteral("DatabaseViewSelector"));
    viewSelector_->setMinimumWidth(160);
    viewSelector_->setMaximumWidth(240);
    viewSelector_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    viewSelector_->setMinimumContentsLength(8);
    viewSelector_->setAccessibleName(QStringLiteral("当前视图"));
    viewSelector_->setToolTip(QStringLiteral("切换已保存的数据库视图；“全部笔记”为内置默认视图"));
    viewLayout->addWidget(viewSelector_);

    defaultBadge_ = new QLabel(QStringLiteral("默认视图"), this);
    defaultBadge_->setObjectName(QStringLiteral("DatabaseDefaultBadge"));
    defaultBadge_->setAlignment(Qt::AlignCenter);
    defaultBadge_->setAccessibleName(QStringLiteral("默认视图标记"));
    defaultBadge_->setToolTip(QStringLiteral("启动数据库视图时默认恢复的视图"));
    defaultBadge_->setVisible(false);
    viewLayout->addWidget(defaultBadge_);

    viewNameEdit_ = new QLineEdit(this);
    viewNameEdit_->setObjectName(QStringLiteral("DatabaseViewNameEdit"));
    viewNameEdit_->setPlaceholderText(QStringLiteral("新视图名称…"));
    viewNameEdit_->setClearButtonEnabled(true);
    viewNameEdit_->setMinimumWidth(130);
    viewNameEdit_->setAccessibleName(QStringLiteral("新视图名称"));
    viewNameEdit_->setToolTip(QStringLiteral("输入名称后，将当前筛选、标签、排序与列可见性保存为新视图"));
    viewLayout->addWidget(viewNameEdit_, 1);

    saveAsViewButton_ = new QPushButton(QStringLiteral("保存为新视图"), this);
    saveAsViewButton_->setObjectName(QStringLiteral("DatabaseSaveAsViewButton"));
    saveAsViewButton_->setAutoDefault(false);
    saveAsViewButton_->setAccessibleName(QStringLiteral("保存为新视图"));
    saveAsViewButton_->setToolTip(QStringLiteral("将当前筛选、标签、排序与列可见性保存为新视图"));
    viewLayout->addWidget(saveAsViewButton_);

    rootLayout->addLayout(viewLayout);

    // 第三行：列可见性、视图管理与导出
    auto* actionLayout = new QHBoxLayout();
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(8);

    columnMenu_ = new QMenu(this);
    columnMenu_->setObjectName(QStringLiteral("DatabaseColumnMenu"));

    columnButton_ = new QPushButton(QStringLiteral("显示列"), this);
    columnButton_->setObjectName(QStringLiteral("DatabaseColumnButton"));
    columnButton_->setAutoDefault(false);
    columnButton_->setMenu(columnMenu_);
    columnButton_->setAccessibleName(QStringLiteral("显示列"));
    columnButton_->setToolTip(QStringLiteral("勾选要显示的自定义字段列（导出仅包含可见列）"));
    actionLayout->addWidget(columnButton_);

    saveViewButton_ = new QPushButton(QStringLiteral("保存视图"), this);
    saveViewButton_->setObjectName(QStringLiteral("DatabaseSaveViewButton"));
    saveViewButton_->setAutoDefault(false);
    saveViewButton_->setAccessibleName(QStringLiteral("保存当前视图"));
    saveViewButton_->setToolTip(QStringLiteral("用当前筛选、标签、排序与列可见性更新当前视图"));
    actionLayout->addWidget(saveViewButton_);

    renameViewButton_ = new QPushButton(QStringLiteral("重命名"), this);
    renameViewButton_->setObjectName(QStringLiteral("DatabaseRenameViewButton"));
    renameViewButton_->setAutoDefault(false);
    renameViewButton_->setAccessibleName(QStringLiteral("重命名视图"));
    renameViewButton_->setToolTip(QStringLiteral("重命名当前视图"));
    actionLayout->addWidget(renameViewButton_);

    deleteViewButton_ = new QPushButton(QStringLiteral("删除"), this);
    deleteViewButton_->setObjectName(QStringLiteral("DatabaseDeleteViewButton"));
    deleteViewButton_->setAutoDefault(false);
    deleteViewButton_->setAccessibleName(QStringLiteral("删除视图"));
    deleteViewButton_->setToolTip(QStringLiteral("删除当前视图"));
    actionLayout->addWidget(deleteViewButton_);

    defaultViewButton_ = new QPushButton(QStringLiteral("设为默认"), this);
    defaultViewButton_->setObjectName(QStringLiteral("DatabaseDefaultViewButton"));
    defaultViewButton_->setAutoDefault(false);
    defaultViewButton_->setAccessibleName(QStringLiteral("设为默认视图"));
    defaultViewButton_->setToolTip(QStringLiteral("将当前视图设为启动时默认恢复的视图"));
    actionLayout->addWidget(defaultViewButton_);

    actionLayout->addStretch(1);

    exportButton_ = new QPushButton(QStringLiteral("导出视图…"), this);
    exportButton_->setObjectName(QStringLiteral("DatabaseExportButton"));
    exportButton_->setAutoDefault(false);
    exportButton_->setAccessibleName(QStringLiteral("导出当前视图"));
    exportButton_->setToolTip(QStringLiteral("将当前视图的筛选、排序与可见列导出为 CSV 或 Markdown 表格（空结果仅导出表头）"));
    actionLayout->addWidget(exportButton_);

    rootLayout->addLayout(actionLayout);

    auto* tree = new DatabaseTree(this);
    tree_ = tree;
    tree->setDoubleClickHandler([this](QTreeWidgetItem* item) {
        return activateRow(item);
    });
    tree->setObjectName(QStringLiteral("DatabaseTree"));
    tree->setColumnCount(kFixedColumnCount);
    tree->setHeaderLabels(QStringList()
                          << QStringLiteral("标题")
                          << QStringLiteral("标签")
                          << QStringLiteral("字数")
                          << QStringLiteral("修改时间")
                          << QStringLiteral("反链数")
                          << QStringLiteral("路径"));
    tree->setRootIsDecorated(false);
    tree->setUniformRowHeights(true);
    tree->setAlternatingRowColors(true);
    tree->setTextElideMode(Qt::ElideRight);
    tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setWordWrap(false);
    tree->setSortingEnabled(true);
    tree->header()->setSectionsClickable(true);
    tree->header()->setSortIndicatorShown(true);
    tree->header()->setStretchLastSection(false);
    tree->header()->setMinimumSectionSize(56);
    tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    tree->header()->setSortIndicator(0, Qt::AscendingOrder);
    tree->sortItems(0, Qt::AscendingOrder);
    rootLayout->addWidget(tree_, 1);

    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("DatabaseStatusLabel"));
    statusLabel_->setAccessibleName(QStringLiteral("状态提示"));
    statusLabel_->setWordWrap(false);
    statusLabel_->setMinimumHeight(18);
    statusLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusLabel_->setText(QString());
    rootLayout->addWidget(statusLabel_);

    updateIcons();
    updatePaletteStyles();

    connect(searchEdit_, &QLineEdit::textChanged, this, [this](const QString&) {
        refreshTable();
        markDirty();
    });
    connect(tagFilter_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                refreshTable();
                markDirty();
            });
    connect(tree_->header(), &QHeaderView::sortIndicatorChanged, this,
            [this](int section, Qt::SortOrder order) {
                if (suppressDirty_) {
                    return;
                }
                const QString key = sortKeyForColumn(section);
                if (!key.isEmpty()) {
                    sortKey_ = key;
                }
                sortOrder_ = order;
                markDirty();
            });
    connect(viewSelector_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (suppressDirty_ || index < 0) {
                    return;
                }
                const QString id = viewSelector_->itemData(index).toString();
                if (id == currentViewId_) {
                    return;
                }
                QString error;
                if (!switchToView(id, &error)) {
                    const QSignalBlocker blocker(viewSelector_);
                    const int restore = currentViewId_.isEmpty()
                        ? 0
                        : viewSelector_->findData(currentViewId_);
                    viewSelector_->setCurrentIndex(restore < 0 ? 0 : restore);
                    if (!error.isEmpty()) {
                        showStatus(error, 2);
                    }
                }
            });
    connect(tree_, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem* item, int column) {
                if (column == 0) {
                    activateRow(item);
                }
            });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) { activateRow(item); });
    connect(tree_, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem* item, int) { activateRow(item); });

    const auto submitNewView = [this]() {
        const QString name = viewNameEdit_->text();
        QString error;
        if (!saveCurrentViewAs(name, &error)) {
            if (name.trimmed().isEmpty()) {
                viewNameEdit_->setFocus();
            } else {
                viewNameEdit_->setFocus();
                viewNameEdit_->selectAll();
            }
            return;
        }
        viewNameEdit_->clear();
    };
    connect(saveAsViewButton_, &QPushButton::clicked, this, submitNewView);
    connect(viewNameEdit_, &QLineEdit::returnPressed, this, submitNewView);

    connect(saveViewButton_, &QPushButton::clicked, this, [this]() {
        updateCurrentView();
    });
    connect(renameViewButton_, &QPushButton::clicked, this, [this]() {
        if (currentViewId_.isEmpty()) {
            showStatus(QStringLiteral("内置视图“%1”不可重命名").arg(currentViewName()), 2);
            return;
        }
        bool ok = false;
        const QString currentName = currentViewName();
        const QString input = QInputDialog::getText(this,
                                                    QStringLiteral("重命名视图"),
                                                    QStringLiteral("视图名称："),
                                                    QLineEdit::Normal,
                                                    currentName,
                                                    &ok);
        if (!ok) {
            return;
        }
        QString error;
        if (!renameCurrentView(input, &error)) {
            QMessageBox::warning(this, QStringLiteral("重命名失败"),
                                 error.isEmpty() ? QStringLiteral("重命名视图失败") : error);
        }
    });
    connect(deleteViewButton_, &QPushButton::clicked, this, [this]() {
        if (currentViewId_.isEmpty()) {
            showStatus(QStringLiteral("内置视图“%1”不可删除").arg(currentViewName()), 2);
            return;
        }
        const QString name = currentViewName();
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            QStringLiteral("删除视图"),
            QStringLiteral("确定删除视图“%1”吗？此操作不可撤销。").arg(name),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return;
        }
        QString error;
        if (!deleteCurrentView(&error)) {
            QMessageBox::warning(this, QStringLiteral("删除失败"),
                                 error.isEmpty() ? QStringLiteral("删除视图失败") : error);
        }
    });
    connect(defaultViewButton_, &QPushButton::clicked, this, [this]() {
        QString error;
        if (!setCurrentViewAsDefault(&error)) {
            QMessageBox::warning(this, QStringLiteral("设为默认失败"),
                                 error.isEmpty() ? QStringLiteral("设为默认视图失败") : error);
        }
    });
    connect(exportButton_, &QPushButton::clicked, this, [this]() {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        if (dir.isEmpty()) {
            dir = QDir::homePath();
        }
        const QString defaultPath = QDir(dir).filePath(suggestedExportFileName(QStringLiteral("csv")));
        QString selectedFilter = QStringLiteral("CSV 表格 (*.csv)");
        const QString path = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("导出当前视图"),
            defaultPath,
            QStringLiteral("CSV 表格 (*.csv);;Markdown 表格 (*.md)"),
            &selectedFilter);
        if (path.trimmed().isEmpty()) {
            return;
        }
        const QString suffix = QFileInfo(path).suffix().toLower();
        QString format;
        if (suffix == QStringLiteral("md") || suffix == QStringLiteral("markdown")) {
            format = QStringLiteral("md");
        } else if (suffix == QStringLiteral("csv")) {
            format = QStringLiteral("csv");
        } else {
            format = selectedFilter.contains(QStringLiteral("Markdown"), Qt::CaseInsensitive)
                ? QStringLiteral("md")
                : QStringLiteral("csv");
        }
        QString target = path;
        if (suffix.isEmpty()) {
            target += (format == QStringLiteral("md")) ? QStringLiteral(".md") : QStringLiteral(".csv");
        }
        QString error;
        if (!exportCurrentView(target, format, &error)) {
            const QString message = error.isEmpty() ? QStringLiteral("导出当前视图失败") : error;
            showStatus(message, 2);
            QMessageBox::warning(this, QStringLiteral("导出失败"), message);
            return;
        }
        int exportedCount = 0;
        if (tree_) {
            for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
                QTreeWidgetItem* item = tree_->topLevelItem(i);
                if (item && item->data(0, kKindRole).toInt() == KindNote) {
                    ++exportedCount;
                }
            }
        }
        showStatus(QStringLiteral("已导出 %1 篇笔记到：%2").arg(exportedCount).arg(target), 1);
    });

    setSnapshot(nullptr);
}

void DatabaseViewDialog::initializeViews()
{
    QString loadError;
    if (store_->views().isEmpty()) {
        const QString path = store_->filePath().trimmed();
        const bool existed = !path.isEmpty() && QFileInfo::exists(path);
        QString error;
        if (!store_->load(&error) && existed) {
            loadError = QStringLiteral("视图配置读取失败，已回退到“%1”：%2")
                            .arg(QString::fromUtf8(kBuiltInViewName), error);
        }
    }

    const DatabaseViewConfig* defaultView = store_->defaultView();
    currentViewId_ = defaultView ? defaultView->id : QString();
    refreshViewSelector();
    applyViewConfigState(currentViewId_.isEmpty() ? nullptr : store_->find(currentViewId_));
    dirty_ = false;
    updateViewButtons();
    if (!loadError.isEmpty()) {
        showStatus(loadError, 2);
    }
}

void DatabaseViewDialog::setSnapshot(const WorkspaceSnapshot* snapshot)
{
    ScopedBoolFlag guard(suppressDirty_);
    workspaceRoot_ = snapshot ? snapshot->root : QString();
    rows_.clear();
    customColumns_.clear();
    allTags_.clear();

    if (snapshot) {
        QSet<QString> tagSet;
        QSet<QString> fieldSet;

        for (auto it = snapshot->notes.constBegin(); it != snapshot->notes.constEnd(); ++it) {
            const QString& key = it.key();
            const NoteMeta& meta = it.value();

            RowData row;
            row.key = key;
            row.path = meta.path.isEmpty() ? key : meta.path;
            row.title = meta.title;
            if (row.title.isEmpty()) {
                const QString pathStem = QFileInfo(row.path).completeBaseName();
                row.title = pathStem.isEmpty() ? QFileInfo(key).completeBaseName() : pathStem;
            }
            row.tags = meta.tags;
            row.wordCount = meta.wordCount;
            row.modifiedMs = meta.modifiedMs;
            row.frontMatter = meta.frontMatter;

            auto backlinkIt = snapshot->backlinks.constFind(row.path);
            if (backlinkIt == snapshot->backlinks.constEnd() && row.key != row.path) {
                backlinkIt = snapshot->backlinks.constFind(row.key);
            }
            row.backlinkCount =
                backlinkIt != snapshot->backlinks.constEnd() ? backlinkIt->size() : 0;

            rows_.append(row);

            for (const QString& tag : meta.tags) {
                if (!tag.isEmpty()) {
                    tagSet.insert(tag);
                }
            }
            for (auto fm = meta.frontMatter.constBegin(); fm != meta.frontMatter.constEnd(); ++fm) {
                const QString& field = fm.key();
                if (field.isEmpty()
                    || field.compare(QStringLiteral("title"), Qt::CaseInsensitive) == 0
                    || field.compare(QStringLiteral("tags"), Qt::CaseInsensitive) == 0) {
                    continue;
                }
                fieldSet.insert(field);
            }
        }

        customColumns_ = fieldSet.values();
        std::sort(customColumns_.begin(), customColumns_.end(), lessCaseInsensitive);
        if (customColumns_.size() > kMaxCustomColumns) {
            customColumns_ = customColumns_.mid(0, kMaxCustomColumns);
        }

        allTags_ = tagSet.values();
        std::sort(allTags_.begin(), allTags_.end(), lessCaseInsensitive);
    }

    updateColumns();
    rebuildTagFilter();
    refreshTable();
}

void DatabaseViewDialog::updateColumns()
{
    QStringList headers;
    headers << QStringLiteral("标题")
            << QStringLiteral("标签")
            << QStringLiteral("字数")
            << QStringLiteral("修改时间")
            << QStringLiteral("反链数")
            << QStringLiteral("路径");
    headers += customColumns_;

    tree_->setSortingEnabled(false);
    tree_->clear();
    tree_->setColumnCount(headers.size());
    tree_->setHeaderLabels(headers);
    if (QTreeWidgetItem* headerItem = tree_->headerItem()) {
        const int rightAligned = static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        const int leftAligned = static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        for (int column = 0; column < tree_->columnCount(); ++column) {
            headerItem->setTextAlignment(column,
                                         column == 2 || column == 4 ? rightAligned : leftAligned);
        }
    }
    if (tree_->columnCount() > 0) {
        tree_->setColumnWidth(0, 200);
        tree_->setColumnWidth(1, 140);
        tree_->setColumnWidth(2, 70);
        tree_->setColumnWidth(3, 132);
        tree_->setColumnWidth(4, 70);
        tree_->setColumnWidth(5, 260);
        for (int column = kFixedColumnCount; column < tree_->columnCount(); ++column) {
            tree_->setColumnWidth(column, 112);
        }
    }
    tree_->setSortingEnabled(true);
    tree_->header()->setSectionsClickable(true);
    tree_->header()->setSortIndicatorShown(true);
    applySortIndicatorFromState();
    applyColumnVisibility();
    rebuildColumnMenu();
}

void DatabaseViewDialog::populateTagFilter(const QString& selectedTag)
{
    const QSignalBlocker blocker(tagFilter_);
    const QString desired = selectedTag.trimmed();

    tagFilter_->clear();
    tagFilter_->addItem(QStringLiteral("全部标签"), QString());
    for (const QString& tag : allTags_) {
        tagFilter_->addItem(tag, tag);
    }

    if (!desired.isEmpty()) {
        int index = tagFilter_->findData(desired);
        if (index < 0) {
            tagFilter_->addItem(desired, desired);
            index = tagFilter_->count() - 1;
        }
        tagFilter_->setCurrentIndex(index);
    } else {
        tagFilter_->setCurrentIndex(0);
    }
}

void DatabaseViewDialog::rebuildTagFilter()
{
    const QString previousTag = tagFilter_->currentData().toString();
    populateTagFilter(previousTag);
}

void DatabaseViewDialog::refreshTable()
{
    const QString query = searchEdit_->text().trimmed();
    const QString selectedTag = tagFilter_->currentData().toString();

    int sortColumn = tree_->header()->sortIndicatorSection();
    if (sortColumn < 0 || sortColumn >= tree_->columnCount()) {
        sortColumn = 0;
    }
    const Qt::SortOrder sortOrder = tree_->header()->sortIndicatorOrder();

    tree_->setUpdatesEnabled(false);
    tree_->setSortingEnabled(false);
    tree_->clear();
    lastActivatedPath_.clear();
    lastActivatedAtMs_ = 0;

    int visibleCount = 0;
    for (const RowData& row : rows_) {
        if (!selectedTag.isEmpty() && !row.tags.contains(selectedTag)) {
            continue;
        }
        if (!matchesQuery(row, query)) {
            continue;
        }
        appendRow(row);
        ++visibleCount;
    }

    if (visibleCount == 0) {
        auto* placeholder = new QTreeWidgetItem(tree_);
        placeholder->setText(0, rows_.isEmpty() ? QStringLiteral("暂无笔记数据")
                                                : QStringLiteral("没有匹配的笔记"));
        placeholder->setData(0, kKindRole, static_cast<int>(KindPlaceholder));
        placeholder->setFlags(Qt::ItemIsEnabled);
        placeholder->setFirstColumnSpanned(true);
        QFont placeholderFont = tree_->font();
        placeholderFont.setItalic(true);
        placeholder->setFont(0, placeholderFont);
        placeholder->setForeground(0, QBrush(readableMutedColor(tree_, 0.30)));
        placeholder->setTextAlignment(0, Qt::AlignCenter);
        placeholder->setSizeHint(0, QSize(120, 44));
        placeholder->setToolTip(0, rows_.isEmpty() ? QStringLiteral("打开文件夹并建立索引后，这里会列出笔记")
                                                   : QStringLiteral("尝试调整搜索关键字或标签筛选"));
    }

    countLabel_->setText(QStringLiteral("共 %1 篇笔记").arg(visibleCount));
    countLabel_->setToolTip(QStringLiteral("当前显示 %1 篇 / 共 %2 篇").arg(visibleCount).arg(rows_.size()));

    tree_->setSortingEnabled(true);
    tree_->header()->setSectionsClickable(true);
    tree_->header()->setSortIndicatorShown(true);
    tree_->header()->setSortIndicator(sortColumn, sortOrder);
    tree_->sortItems(sortColumn, sortOrder);
    tree_->setUpdatesEnabled(true);
}

void DatabaseViewDialog::appendRow(const RowData& row)
{
    auto* item = new NoteTreeItem(tree_);
    item->setData(0, Qt::UserRole, row.path);
    item->setData(0, kKindRole, static_cast<int>(KindNote));
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);

    const int leftAligned = static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    const int rightAligned = static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);

    // 标题
    item->setText(0, row.title);
    item->setData(0, kSortRole, row.title);
    item->setTextAlignment(0, leftAligned);
    item->setToolTip(0, row.path.isEmpty() ? row.title
                                           : QStringLiteral("%1\n%2").arg(row.title, row.path));

    // 标签
    const QString tagsText = row.tags.join(QStringLiteral(", "));
    item->setText(1, tagsText);
    item->setData(1, kSortRole, tagsText);
    item->setTextAlignment(1, leftAligned);
    item->setToolTip(1, tagsText.isEmpty() ? QStringLiteral("无标签") : tagsText);

    // 字数
    item->setText(2, QString::number(row.wordCount));
    item->setData(2, kSortRole, static_cast<qlonglong>(row.wordCount));
    item->setTextAlignment(2, rightAligned);
    item->setToolTip(2, QStringLiteral("%1 字").arg(row.wordCount));

    // 修改时间
    QString modifiedText;
    if (row.modifiedMs > 0) {
        modifiedText = QDateTime::fromMSecsSinceEpoch(row.modifiedMs)
                           .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    }
    item->setText(3, modifiedText);
    item->setData(3, kSortRole, static_cast<qlonglong>(row.modifiedMs));
    item->setTextAlignment(3, leftAligned);
    if (!modifiedText.isEmpty()) {
        item->setToolTip(3, modifiedText);
    }

    // 反链数
    item->setText(4, QString::number(row.backlinkCount));
    item->setData(4, kSortRole, static_cast<qlonglong>(row.backlinkCount));
    item->setTextAlignment(4, rightAligned);
    item->setToolTip(4, QStringLiteral("%1 条反向链接").arg(row.backlinkCount));

    // 路径
    item->setText(5, row.path);
    item->setData(5, kSortRole, row.path);
    item->setTextAlignment(5, leftAligned);
    item->setToolTip(5, row.path);

    // 自定义 front matter 字段列
    for (int i = 0; i < customColumns_.size(); ++i) {
        const int column = kFixedColumnCount + i;
        const QString value = row.frontMatter.value(customColumns_.at(i));
        item->setText(column, value);
        item->setData(column, kSortRole, value);
        if (!value.isEmpty()) {
            item->setToolTip(column, value);
        }
    }
}

bool DatabaseViewDialog::matchesQuery(const RowData& row, const QString& query)
{
    if (query.isEmpty()) {
        return true;
    }
    if (row.title.contains(query, Qt::CaseInsensitive)) {
        return true;
    }
    if (row.path.contains(query, Qt::CaseInsensitive)) {
        return true;
    }
    for (const QString& tag : row.tags) {
        if (tag.contains(query, Qt::CaseInsensitive)) {
            return true;
        }
    }
    for (auto it = row.frontMatter.constBegin(); it != row.frontMatter.constEnd(); ++it) {
        if (it.key().contains(query, Qt::CaseInsensitive)
            || it.value().contains(query, Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

bool DatabaseViewDialog::activateRow(QTreeWidgetItem* item)
{
    if (!item) {
        return false;
    }
    if (item->data(0, kKindRole).toInt() != KindNote) {
        return false;
    }
    const QString path = item->data(0, Qt::UserRole).toString();
    if (path.isEmpty()) {
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (lastActivatedPath_ == path && now - lastActivatedAtMs_ < kActivationDedupeMs) {
        return true;
    }
    lastActivatedPath_ = path;
    lastActivatedAtMs_ = now;

    emit locationActivated(path, 0);
    return true;
}

QString DatabaseViewDialog::currentViewId() const
{
    return currentViewId_;
}

QString DatabaseViewDialog::currentViewName() const
{
    if (!currentViewId_.isEmpty() && store_) {
        if (const DatabaseViewConfig* view = store_->find(currentViewId_)) {
            return view->name;
        }
    }
    return QString::fromUtf8(kBuiltInViewName);
}

void DatabaseViewDialog::refreshViewSelector()
{
    if (!viewSelector_) {
        return;
    }
    const QSignalBlocker blocker(viewSelector_);
    viewSelector_->clear();
    viewSelector_->addItem(QString::fromUtf8(kBuiltInViewName), QString());
    viewSelector_->setItemData(0, QStringLiteral("内置默认视图：不筛选、按标题升序、显示全部列"),
                               Qt::ToolTipRole);
    if (store_) {
        for (const DatabaseViewConfig& view : store_->views()) {
            const int index = viewSelector_->count();
            viewSelector_->addItem(view.name, view.id);
            QString tip = QStringLiteral("自定义视图");
            if (store_->defaultViewId() == view.id) {
                tip += QStringLiteral("（默认）");
            }
            viewSelector_->setItemData(index, tip, Qt::ToolTipRole);
        }
    }
    int target = 0;
    if (!currentViewId_.isEmpty()) {
        target = viewSelector_->findData(currentViewId_);
        if (target < 0) {
            currentViewId_.clear();
            target = 0;
        }
    }
    viewSelector_->setCurrentIndex(target);
    updateViewButtons();
}

void DatabaseViewDialog::applyViewConfigState(const DatabaseViewConfig* config)
{
    ScopedBoolFlag guard(suppressDirty_);
    const bool builtIn = (config == nullptr);

    showAllCustomColumns_ = builtIn;
    visibleCustomColumns_.clear();

    QString filterText;
    QString selectedTag;
    QString sortKey = QStringLiteral("title");
    Qt::SortOrder order = Qt::AscendingOrder;

    if (!builtIn) {
        filterText = config->filterText;
        if (!config->tags.isEmpty()) {
            selectedTag = config->tags.first();
        }
        sortKey = config->sortColumn.trimmed();
        if (sortKey.isEmpty()) {
            sortKey = QStringLiteral("title");
        }
        order = config->sortDirection == DatabaseViewSortDirection::Descending
            ? Qt::DescendingOrder
            : Qt::AscendingOrder;
        visibleCustomColumns_ = config->visibleCustomColumns;
    }

    sortKey_ = sortKey;
    sortOrder_ = order;

    {
        const QSignalBlocker blocker(searchEdit_);
        searchEdit_->setText(filterText);
    }
    populateTagFilter(selectedTag);
    applySortIndicatorFromState();
    applyColumnVisibility();
    refreshTable();
}

void DatabaseViewDialog::applySortIndicatorFromState()
{
    if (!tree_ || !tree_->header() || tree_->columnCount() <= 0) {
        return;
    }
    int column = columnIndexForSortKey(sortKey_);
    if (column < 0 || column >= tree_->columnCount()) {
        column = 0;
    }
    const QSignalBlocker blocker(tree_->header());
    tree_->header()->setSortIndicatorShown(true);
    tree_->header()->setSortIndicator(column, sortOrder_);
}

void DatabaseViewDialog::applyColumnVisibility()
{
    if (!tree_) {
        return;
    }
    for (int i = 0; i < customColumns_.size(); ++i) {
        const int column = kFixedColumnCount + i;
        if (column >= tree_->columnCount()) {
            continue;
        }
        const bool visible = showAllCustomColumns_
            || containsColumnName(visibleCustomColumns_, customColumns_.at(i));
        tree_->setColumnHidden(column, !visible);
    }
    if (columnMenu_) {
        const QList<QAction*> actions = columnMenu_->actions();
        for (QAction* action : actions) {
            const QString name = action->data().toString();
            if (name.isEmpty()) {
                continue;
            }
            const bool visible = showAllCustomColumns_
                || containsColumnName(visibleCustomColumns_, name);
            if (action->isChecked() != visible) {
                const QSignalBlocker blocker(action);
                action->setChecked(visible);
            }
        }
    }
}

void DatabaseViewDialog::rebuildColumnMenu()
{
    if (!columnMenu_) {
        return;
    }
    columnMenu_->clear();
    for (int i = 0; i < customColumns_.size(); ++i) {
        const QString name = customColumns_.at(i);
        QAction* action = columnMenu_->addAction(name);
        action->setObjectName(QStringLiteral("DatabaseColumnAction_%1").arg(i));
        action->setData(name);
        action->setCheckable(true);
        const bool visible = showAllCustomColumns_
            || containsColumnName(visibleCustomColumns_, name);
        action->setChecked(visible);
        action->setToolTip(QStringLiteral("显示或隐藏自定义列“%1”").arg(name));
        connect(action, &QAction::toggled, this, [this, name](bool checked) {
            onCustomColumnToggled(name, checked);
        });
    }
    if (customColumns_.isEmpty()) {
        QAction* empty = columnMenu_->addAction(QStringLiteral("暂无自定义列"));
        empty->setEnabled(false);
    }
    if (columnButton_) {
        const bool hasCustomColumns = !customColumns_.isEmpty();
        columnButton_->setEnabled(hasCustomColumns);
        columnButton_->setToolTip(hasCustomColumns
                                      ? QStringLiteral("勾选要显示的自定义字段列（导出仅包含可见列）")
                                      : QStringLiteral("当前笔记没有 front matter 自定义字段列"));
    }
}

void DatabaseViewDialog::onCustomColumnToggled(const QString& columnName, bool visible)
{
    if (suppressDirty_) {
        return;
    }
    int customIndex = -1;
    for (int i = 0; i < customColumns_.size(); ++i) {
        if (customColumns_.at(i).compare(columnName, Qt::CaseInsensitive) == 0) {
            customIndex = i;
            break;
        }
    }
    if (customIndex < 0 || !tree_) {
        return;
    }
    tree_->setColumnHidden(kFixedColumnCount + customIndex, !visible);
    showAllCustomColumns_ = false;
    visibleCustomColumns_ = currentVisibleCustomColumns();
    markDirty();
}

QStringList DatabaseViewDialog::currentVisibleCustomColumns() const
{
    QStringList visible;
    if (!tree_) {
        return visible;
    }
    for (int i = 0; i < customColumns_.size(); ++i) {
        const int column = kFixedColumnCount + i;
        if (column < tree_->columnCount() && !tree_->isColumnHidden(column)) {
            visible.append(customColumns_.at(i));
        }
    }
    return visible;
}

int DatabaseViewDialog::columnIndexForSortKey(const QString& sortKey) const
{
    const QString key = sortKey.trimmed();
    if (key.isEmpty()) {
        return 0;
    }
    const QString lower = key.toLower();
    if (lower == QStringLiteral("title") || key == QStringLiteral("标题")) {
        return 0;
    }
    if (lower == QStringLiteral("tags") || key == QStringLiteral("标签")) {
        return 1;
    }
    if (lower == QStringLiteral("words") || key == QStringLiteral("字数")) {
        return 2;
    }
    if (lower == QStringLiteral("modified") || key == QStringLiteral("修改时间")) {
        return 3;
    }
    if (lower == QStringLiteral("backlinks") || key == QStringLiteral("反链数")) {
        return 4;
    }
    if (lower == QStringLiteral("path") || key == QStringLiteral("路径")) {
        return 5;
    }
    for (int i = 0; i < customColumns_.size(); ++i) {
        if (customColumns_.at(i).compare(key, Qt::CaseInsensitive) == 0) {
            return kFixedColumnCount + i;
        }
    }
    return -1;
}

QString DatabaseViewDialog::sortKeyForColumn(int column) const
{
    switch (column) {
    case 0:
        return QStringLiteral("title");
    case 1:
        return QStringLiteral("tags");
    case 2:
        return QStringLiteral("words");
    case 3:
        return QStringLiteral("modified");
    case 4:
        return QStringLiteral("backlinks");
    case 5:
        return QStringLiteral("path");
    default:
        break;
    }
    const int customIndex = column - kFixedColumnCount;
    if (customIndex >= 0 && customIndex < customColumns_.size()) {
        return customColumns_.at(customIndex);
    }
    return QString();
}

DatabaseViewConfig DatabaseViewDialog::captureConfig(const QString& id, const QString& name) const
{
    DatabaseViewConfig config;
    config.id = id;
    config.name = name;
    config.filterText = searchEdit_ ? searchEdit_->text() : QString();
    if (tagFilter_) {
        const QString tag = tagFilter_->currentData().toString();
        if (!tag.isEmpty()) {
            config.tags.append(tag);
        }
    }
    config.sortColumn = sortKey_;
    config.sortDirection = sortOrder_ == Qt::DescendingOrder
        ? DatabaseViewSortDirection::Descending
        : DatabaseViewSortDirection::Ascending;
    config.visibleCustomColumns = currentVisibleCustomColumns();
    return config;
}

void DatabaseViewDialog::updateViewButtons()
{
    if (!defaultBadge_ || !saveViewButton_ || !renameViewButton_ || !deleteViewButton_
        || !defaultViewButton_) {
        return;
    }
    const bool builtIn = currentViewId_.isEmpty();
    const QString defaultId = store_ ? store_->defaultViewId() : QString();
    const bool isDefault = builtIn ? defaultId.isEmpty() : (defaultId == currentViewId_);

    defaultBadge_->setVisible(isDefault);

    saveViewButton_->setEnabled(!builtIn);
    saveViewButton_->setToolTip(builtIn
                                    ? QStringLiteral("内置视图“%1”不可修改；请使用“保存为新视图”").arg(currentViewName())
                                    : QStringLiteral("用当前筛选、标签、排序与列可见性更新当前视图"));

    renameViewButton_->setEnabled(!builtIn);
    renameViewButton_->setToolTip(builtIn
                                      ? QStringLiteral("内置视图“%1”不可重命名").arg(currentViewName())
                                      : QStringLiteral("重命名当前视图"));

    deleteViewButton_->setEnabled(!builtIn);
    deleteViewButton_->setToolTip(builtIn
                                      ? QStringLiteral("内置视图“%1”不可删除").arg(currentViewName())
                                      : QStringLiteral("删除当前视图"));

    defaultViewButton_->setEnabled(!builtIn && !isDefault);
    if (builtIn) {
        defaultViewButton_->setToolTip(QStringLiteral("内置视图始终作为无自定义视图时的回退视图"));
    } else if (isDefault) {
        defaultViewButton_->setToolTip(QStringLiteral("当前视图已是默认视图"));
    } else {
        defaultViewButton_->setToolTip(QStringLiteral("将当前视图设为启动时默认恢复的视图"));
    }
}

void DatabaseViewDialog::markDirty()
{
    if (suppressDirty_) {
        return;
    }
    dirty_ = true;
    if (!statusLabel_) {
        return;
    }
    const QString hint = currentViewId_.isEmpty()
        ? QStringLiteral("内置视图“%1”的临时筛选不会自动保存；可保存为新视图").arg(currentViewName())
        : QStringLiteral("视图“%1”已修改，切换或关闭时自动保存").arg(currentViewName());
    if (statusLabel_->text() != hint) {
        showStatus(hint, 1);
    }
}

bool DatabaseViewDialog::persistPendingChanges(QString* error)
{
    clearErrorText(error);
    if (!dirty_) {
        return true;
    }
    if (!store_ || currentViewId_.isEmpty()) {
        // 内置视图的临时筛选不持久化
        dirty_ = false;
        return true;
    }
    const DatabaseViewConfig* existing = store_->find(currentViewId_);
    if (!existing) {
        dirty_ = false;
        return true;
    }
    const DatabaseViewConfig previous = *existing;
    const DatabaseViewConfig config = captureConfig(previous.id, previous.name);
    QString err;
    if (!store_->update(config, &err)) {
        setErrorText(error, err.isEmpty() ? QStringLiteral("保存视图配置失败") : err);
        return false;
    }
    if (!store_->save(&err)) {
        setErrorText(error, err.isEmpty()
                                ? QStringLiteral("保存视图配置失败")
                                : QStringLiteral("保存视图配置失败：%1").arg(err));
        return false;
    }
    dirty_ = false;
    return true;
}

bool DatabaseViewDialog::saveCurrentViewAs(const QString& name, QString* error)
{
    const auto fail = [this, error](const QString& message) {
        setErrorText(error, message);
        showStatus(message, 2);
        return false;
    };
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return fail(QStringLiteral("请输入视图名称"));
    }
    if (trimmed.compare(QString::fromUtf8(kBuiltInViewName), Qt::CaseInsensitive) == 0) {
        return fail(QStringLiteral("视图名称已存在：%1").arg(trimmed));
    }
    if (!store_) {
        return fail(QStringLiteral("视图存储不可用"));
    }

    DatabaseViewConfig config = captureConfig(QString(), trimmed);
    QString err;
    if (!store_->add(&config, &err)) {
        return fail(err.isEmpty() ? QStringLiteral("保存视图失败") : err);
    }
    if (!store_->save(&err)) {
        store_->remove(config.id);
        return fail(err.isEmpty()
                        ? QStringLiteral("保存视图配置失败")
                        : QStringLiteral("保存视图配置失败：%1").arg(err));
    }

    currentViewId_ = config.id;
    showAllCustomColumns_ = false;
    visibleCustomColumns_ = currentVisibleCustomColumns();
    refreshViewSelector();
    applyColumnVisibility();
    dirty_ = false;
    updateViewButtons();
    clearErrorText(error);
    showStatus(QStringLiteral("已保存视图：%1").arg(config.name), 1);
    return true;
}

bool DatabaseViewDialog::updateCurrentView(QString* error)
{
    const auto fail = [this, error](const QString& message) {
        setErrorText(error, message);
        showStatus(message, 2);
        return false;
    };
    if (currentViewId_.isEmpty()) {
        return fail(QStringLiteral("内置视图“%1”不可修改，请使用“保存为新视图”")
                        .arg(currentViewName()));
    }
    if (!store_) {
        return fail(QStringLiteral("视图存储不可用"));
    }
    const DatabaseViewConfig* existing = store_->find(currentViewId_);
    if (!existing) {
        return fail(QStringLiteral("未找到当前视图"));
    }
    const DatabaseViewConfig previous = *existing;
    const DatabaseViewConfig config = captureConfig(previous.id, previous.name);
    QString err;
    if (!store_->update(config, &err)) {
        return fail(err.isEmpty() ? QStringLiteral("保存视图失败") : err);
    }
    if (!store_->save(&err)) {
        QString ignored;
        store_->update(previous, &ignored);
        return fail(err.isEmpty()
                        ? QStringLiteral("保存视图配置失败")
                        : QStringLiteral("保存视图配置失败：%1").arg(err));
    }
    showAllCustomColumns_ = false;
    visibleCustomColumns_ = config.visibleCustomColumns;
    dirty_ = false;
    updateViewButtons();
    clearErrorText(error);
    showStatus(QStringLiteral("已保存视图：%1").arg(previous.name), 1);
    return true;
}

bool DatabaseViewDialog::renameCurrentView(const QString& newName, QString* error)
{
    const auto fail = [this, error](const QString& message) {
        setErrorText(error, message);
        showStatus(message, 2);
        return false;
    };
    if (currentViewId_.isEmpty()) {
        return fail(QStringLiteral("内置视图“%1”不可重命名").arg(currentViewName()));
    }
    if (!store_) {
        return fail(QStringLiteral("视图存储不可用"));
    }
    const QString trimmed = newName.trimmed();
    if (trimmed.compare(QString::fromUtf8(kBuiltInViewName), Qt::CaseInsensitive) == 0) {
        return fail(QStringLiteral("视图名称已存在：%1").arg(trimmed));
    }
    const DatabaseViewConfig* existing = store_->find(currentViewId_);
    if (!existing) {
        return fail(QStringLiteral("未找到当前视图"));
    }
    const QString oldName = existing->name;
    QString err;
    if (!store_->rename(currentViewId_, trimmed, &err)) {
        return fail(err.isEmpty() ? QStringLiteral("重命名视图失败") : err);
    }
    if (!store_->save(&err)) {
        QString ignored;
        store_->rename(currentViewId_, oldName, &ignored);
        return fail(err.isEmpty()
                        ? QStringLiteral("保存视图配置失败")
                        : QStringLiteral("保存视图配置失败：%1").arg(err));
    }
    refreshViewSelector();
    updateViewButtons();
    clearErrorText(error);
    showStatus(QStringLiteral("已重命名为：%1").arg(trimmed), 1);
    return true;
}

bool DatabaseViewDialog::deleteCurrentView(QString* error)
{
    const auto fail = [this, error](const QString& message) {
        setErrorText(error, message);
        showStatus(message, 2);
        return false;
    };
    if (currentViewId_.isEmpty()) {
        return fail(QStringLiteral("内置视图“%1”不可删除").arg(currentViewName()));
    }
    if (!store_) {
        return fail(QStringLiteral("视图存储不可用"));
    }
    const DatabaseViewConfig* existing = store_->find(currentViewId_);
    if (!existing) {
        return fail(QStringLiteral("未找到当前视图"));
    }
    const DatabaseViewConfig backup = *existing;
    const QString removedId = currentViewId_;
    const QString removedName = existing->name;
    const QString previousDefault = store_->defaultViewId();
    QString err;
    if (!store_->remove(removedId, &err)) {
        return fail(err.isEmpty() ? QStringLiteral("删除视图失败") : err);
    }
    if (!store_->save(&err)) {
        DatabaseViewConfig restore = backup;
        QString ignored;
        store_->add(&restore, &ignored);
        if (!previousDefault.isEmpty()) {
            store_->setDefault(previousDefault, &ignored);
        }
        return fail(err.isEmpty()
                        ? QStringLiteral("保存视图配置失败")
                        : QStringLiteral("保存视图配置失败：%1").arg(err));
    }

    const DatabaseViewConfig* nextDefault = store_->defaultView();
    currentViewId_ = nextDefault ? nextDefault->id : QString();
    dirty_ = false;
    refreshViewSelector();
    applyViewConfigState(currentViewId_.isEmpty() ? nullptr : store_->find(currentViewId_));
    updateViewButtons();
    clearErrorText(error);
    showStatus(QStringLiteral("已删除视图：%1").arg(removedName), 1);
    return true;
}

bool DatabaseViewDialog::setCurrentViewAsDefault(QString* error)
{
    const auto fail = [this, error](const QString& message) {
        setErrorText(error, message);
        showStatus(message, 2);
        return false;
    };
    if (currentViewId_.isEmpty()) {
        return fail(QStringLiteral("内置视图“%1”不可设为默认视图").arg(currentViewName()));
    }
    if (!store_) {
        return fail(QStringLiteral("视图存储不可用"));
    }
    const DatabaseViewConfig* existing = store_->find(currentViewId_);
    if (!existing) {
        return fail(QStringLiteral("未找到当前视图"));
    }
    const QString previousDefault = store_->defaultViewId();
    QString err;
    if (!store_->setDefault(currentViewId_, &err)) {
        return fail(err.isEmpty() ? QStringLiteral("设为默认视图失败") : err);
    }
    if (!store_->save(&err)) {
        if (!previousDefault.isEmpty()) {
            QString ignored;
            store_->setDefault(previousDefault, &ignored);
        }
        return fail(err.isEmpty()
                        ? QStringLiteral("保存视图配置失败")
                        : QStringLiteral("保存视图配置失败：%1").arg(err));
    }
    updateViewButtons();
    clearErrorText(error);
    showStatus(QStringLiteral("已将“%1”设为默认视图").arg(existing->name), 1);
    return true;
}

bool DatabaseViewDialog::switchToView(const QString& viewId, QString* error)
{
    const QString targetId = viewId.trimmed();
    if (targetId == currentViewId_) {
        clearErrorText(error);
        return true;
    }
    if (!targetId.isEmpty() && (!store_ || !store_->find(targetId))) {
        const QString message = QStringLiteral("未找到指定的数据库视图");
        setErrorText(error, message);
        showStatus(message, 2);
        return false;
    }

    QString persistError;
    const bool persisted = persistPendingChanges(&persistError);

    currentViewId_ = targetId;
    if (viewSelector_) {
        const QSignalBlocker blocker(viewSelector_);
        int index = targetId.isEmpty() ? 0 : viewSelector_->findData(targetId);
        if (index < 0) {
            index = 0;
        }
        viewSelector_->setCurrentIndex(index);
    }
    applyViewConfigState(currentViewId_.isEmpty() ? nullptr : store_->find(currentViewId_));
    dirty_ = false;
    updateViewButtons();

    if (!persisted) {
        setErrorText(error, persistError);
        showStatus(QStringLiteral("视图已切换，但原视图保存失败：%1").arg(persistError), 2);
    } else {
        clearErrorText(error);
        if (statusTone_ == 1 && statusLabel_ && !statusLabel_->text().isEmpty()) {
            showStatus(QString(), 0);
        }
    }
    return true;
}

void DatabaseViewDialog::collectVisibleExportData(QStringList* headers,
                                                  QVector<QStringList>* rows,
                                                  QVector<bool>* rightAligned) const
{
    headers->clear();
    rows->clear();
    rightAligned->clear();
    if (!tree_ || !tree_->headerItem()) {
        return;
    }
    QVector<int> visibleColumns;
    for (int column = 0; column < tree_->columnCount(); ++column) {
        if (tree_->isColumnHidden(column)) {
            continue;
        }
        visibleColumns.append(column);
        headers->append(tree_->headerItem()->text(column));
        const int alignment = tree_->headerItem()->textAlignment(column);
        rightAligned->append((alignment & Qt::AlignRight) != 0);
    }
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree_->topLevelItem(i);
        if (!item || item->data(0, kKindRole).toInt() != KindNote) {
            continue;
        }
        QStringList cells;
        cells.reserve(visibleColumns.size());
        for (int column : visibleColumns) {
            cells.append(item->text(column));
        }
        rows->append(cells);
    }
}

bool DatabaseViewDialog::exportCurrentView(const QString& filePath, const QString& format,
                                           QString* error) const
{
    const auto fail = [error](const QString& message) {
        setErrorText(error, message);
        return false;
    };
    if (filePath.trimmed().isEmpty()) {
        return fail(QStringLiteral("导出路径不能为空"));
    }
    const QString normalizedFormat = format.trimmed().toLower();
    const bool markdown = (normalizedFormat == QStringLiteral("md")
                           || normalizedFormat == QStringLiteral("markdown"));
    const bool csv = (normalizedFormat == QStringLiteral("csv"));
    if (!markdown && !csv) {
        return fail(QStringLiteral("不支持的导出格式：%1（支持 CSV 与 Markdown）").arg(format));
    }

    QStringList headers;
    QVector<QStringList> rows;
    QVector<bool> rightAligned;
    collectVisibleExportData(&headers, &rows, &rightAligned);

    QByteArray payload;
    if (csv) {
        QString text;
        const auto appendRow = [&text](const QStringList& cells) {
            QStringList escaped;
            escaped.reserve(cells.size());
            for (const QString& cell : cells) {
                escaped.append(csvCell(cell));
            }
            text += escaped.join(QLatin1Char(',')) + QStringLiteral("\r\n");
        };
        appendRow(headers);
        for (const QStringList& row : rows) {
            appendRow(row);
        }
        payload = QByteArray("\xEF\xBB\xBF", 3) + text.toUtf8();
    } else {
        QString viewName = currentViewName();
        viewName.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
        viewName.replace(QLatin1Char('\r'), QLatin1Char(' '));
        viewName.replace(QLatin1Char('\n'), QLatin1Char(' '));
        if (viewName.trimmed().isEmpty()) {
            viewName = QString::fromUtf8(kBuiltInViewName);
        }
        QString markdown;
        markdown += QStringLiteral("# %1\n\n").arg(viewName);
        markdown += QStringLiteral("> 导出时间：%1 · 共 %2 篇笔记\n\n")
                        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")))
                        .arg(rows.size());
        QStringList headerCells;
        headerCells.reserve(headers.size());
        for (const QString& header : headers) {
            headerCells.append(markdownCell(header));
        }
        markdown += QStringLiteral("| %1 |\n").arg(headerCells.join(QStringLiteral(" | ")));
        QStringList separators;
        separators.reserve(headers.size());
        for (int i = 0; i < headers.size(); ++i) {
            const bool right = (i < rightAligned.size()) && rightAligned.at(i);
            separators.append(right ? QStringLiteral("---:") : QStringLiteral("---"));
        }
        markdown += QStringLiteral("| %1 |\n").arg(separators.join(QStringLiteral(" | ")));
        for (const QStringList& row : rows) {
            QStringList cells;
            cells.reserve(row.size());
            for (const QString& cell : row) {
                cells.append(markdownCell(cell));
            }
            markdown += QStringLiteral("| %1 |\n").arg(cells.join(QStringLiteral(" | ")));
        }
        payload = markdown.toUtf8();
    }

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("无法写入导出文件：%1").arg(file.errorString()));
    }
    if (file.write(payload) != payload.size()) {
        const QString writeError = file.errorString();
        file.cancelWriting();
        return fail(QStringLiteral("写入导出文件失败：%1").arg(writeError));
    }
    if (!file.commit()) {
        return fail(QStringLiteral("保存导出文件失败：%1").arg(file.errorString()));
    }
    clearErrorText(error);
    return true;
}

QString DatabaseViewDialog::suggestedExportFileName(const QString& format) const
{
    const QString normalizedFormat = format.trimmed().toLower();
    const QString extension = (normalizedFormat == QStringLiteral("md")
                               || normalizedFormat == QStringLiteral("markdown"))
        ? QStringLiteral("md")
        : QStringLiteral("csv");
    QString workspace;
    if (!workspaceRoot_.trimmed().isEmpty()) {
        workspace = QFileInfo(workspaceRoot_).fileName();
    }
    if (workspace.trimmed().isEmpty()) {
        workspace = QStringLiteral("工作区");
    }
    QString viewName = currentViewName();
    if (viewName.trimmed().isEmpty()) {
        viewName = QString::fromUtf8(kBuiltInViewName);
    }
    return QStringLiteral("%1-%2.%3")
        .arg(sanitizeFileNameComponent(workspace, QStringLiteral("工作区")),
             sanitizeFileNameComponent(viewName, QStringLiteral("视图")),
             extension);
}

void DatabaseViewDialog::updateIcons()
{
    if (searchIconAction_) {
        searchIconAction_->setIcon(makeAppIcon(AppIcon::Search, paletteTextColor(this, 160)));
    }
    const auto buttonColor = [](QPushButton* button, const QColor& fallback) {
        if (!button) {
            return fallback;
        }
        QColor color = button->palette().color(QPalette::ButtonText);
        if (!color.isValid()) {
            color = button->palette().color(QPalette::WindowText);
        }
        return color.isValid() ? color : fallback;
    };
    const QColor fallback = palette().color(QPalette::WindowText);
    if (saveAsViewButton_) {
        saveAsViewButton_->setIcon(makeAppIcon(AppIcon::Save, buttonColor(saveAsViewButton_, fallback)));
    }
    if (saveViewButton_) {
        saveViewButton_->setIcon(makeAppIcon(AppIcon::Save, buttonColor(saveViewButton_, fallback)));
    }
    if (deleteViewButton_) {
        deleteViewButton_->setIcon(makeAppIcon(AppIcon::Delete, buttonColor(deleteViewButton_, fallback)));
    }
    if (exportButton_) {
        exportButton_->setIcon(makeAppIcon(AppIcon::Export, buttonColor(exportButton_, fallback)));
    }
}

void DatabaseViewDialog::updatePlaceholderColors()
{
    if (!tree_) {
        return;
    }
    const QColor color = readableMutedColor(tree_, 0.30);
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree_->topLevelItem(i);
        if (item && item->data(0, kKindRole).toInt() == KindPlaceholder) {
            item->setForeground(0, QBrush(color));
        }
    }
}

void DatabaseViewDialog::updatePaletteStyles()
{
    const QColor windowBg = widgetWindowBackground(this);
    if (statusLabel_) {
        const QColor textColor = widgetWindowTextColor(this);
        const QColor accent = widgetAccentColor(this);
        const QColor neutral = ensureContrast(mixOverBase(textColor, windowBg, 0.62), windowBg, 4.5);
        const QColor info = ensureContrast(accent, windowBg, 4.5);
        const QColor error = ensureContrast(QColor(QStringLiteral("#c0392b")), windowBg, 4.5);
        const QColor toneColor = statusTone_ == 2 ? error : (statusTone_ == 1 ? info : neutral);
        statusLabel_->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 9pt; font-weight: bold; }")
                                        .arg(toneColor.name()));
    }
    if (defaultBadge_) {
        const QColor accent = widgetAccentColor(this);
        const QColor chipBg = mixOverBase(accent, windowBg, 0.14);
        const QColor chipBorder = mixOverBase(accent, windowBg, 0.40);
        const QColor chipText = ensureContrast(accent, chipBg, 4.5);
        defaultBadge_->setStyleSheet(
            QStringLiteral("QLabel { color: %1; background-color: %2; border: 1px solid %3; "
                           "border-radius: 9px; padding: 2px 8px; font-size: 9pt; font-weight: bold; }")
                .arg(chipText.name(), chipBg.name(), chipBorder.name()));
    }
}

void DatabaseViewDialog::showStatus(const QString& message, int tone)
{
    if (!statusLabel_) {
        return;
    }
    statusTone_ = qBound(0, tone, 2);
    statusLabel_->setText(message);
    statusLabel_->setToolTip(message);
    updatePaletteStyles();
}

void DatabaseViewDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)) {
        updateIcons();
        updatePlaceholderColors();
        updatePaletteStyles();
    }
}

void DatabaseViewDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    updateIcons();
    updatePlaceholderColors();
    updatePaletteStyles();
}

void DatabaseViewDialog::closeEvent(QCloseEvent* event)
{
    persistPendingChanges(nullptr);
    QDialog::closeEvent(event);
}

void DatabaseViewDialog::done(int result)
{
    persistPendingChanges(nullptr);
    QDialog::done(result);
}

} // namespace qingmo
