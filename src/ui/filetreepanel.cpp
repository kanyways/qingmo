// QingMo - 文件树面板实现
#include "ui/filetreepanel.h"

#include "core/naturalcompare.h"
#include "ui/appicons.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHeaderView>
#include <QIcon>
#include <QMouseEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace qingmo {

namespace {

bool isSupportedDocument(const QString& suffix)
{
    static const QStringList kExtensions = {
        QStringLiteral("md"),
        QStringLiteral("markdown"),
        QStringLiteral("mdown"),
        QStringLiteral("mkd"),
        QStringLiteral("txt")
    };
    return kExtensions.contains(suffix.toLower());
}

int pathDepth(const QString& path)
{
    return path.count(QLatin1Char('/'));
}

} // namespace

/**
 * 文件树过滤与排序代理：
 * 目录始终可见，文件仅保留受支持的文本文档后缀，隐藏隐藏项；
 * 排序时目录优先，同类按自然顺序且不区分大小写。
 */
class FileTreeFilterProxyModel : public QSortFilterProxyModel
{
public:
    explicit FileTreeFilterProxyModel(QObject* parent = nullptr)
        : QSortFilterProxyModel(parent)
    {
    }

    /** 设置目录/文档线性图标；无效颜色表示回退系统默认图标。 */
    void setIconColors(const QColor& folderColor, const QColor& fileColor)
    {
        folderIcon_ = folderColor.isValid() ? QIcon(makeAppIcon(AppIcon::Files, folderColor)) : QIcon();
        fileIcon_ = fileColor.isValid() ? QIcon(makeAppIcon(AppIcon::File, fileColor)) : QIcon();
    }

    /** 装饰角色返回与全局一致的线性图标，其余角色沿用系统模型数据。 */
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (role == Qt::DecorationRole && index.isValid()) {
            const QFileSystemModel* fs = qobject_cast<const QFileSystemModel*>(sourceModel());
            if (fs) {
                const QFileInfo info = fs->fileInfo(mapToSource(index));
                if (info.isDir() && !folderIcon_.isNull()) {
                    return folderIcon_;
                }
                if (!info.isDir() && !fileIcon_.isNull()) {
                    return fileIcon_;
                }
            }
        }
        return QSortFilterProxyModel::data(index, role);
    }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override
    {
        QFileSystemModel* fs = qobject_cast<QFileSystemModel*>(sourceModel());
        if (!fs) {
            return true;
        }
        const QModelIndex index = fs->index(sourceRow, 0, sourceParent);
        if (!index.isValid()) {
            return false;
        }
        const QFileInfo info = fs->fileInfo(index);
        if (info.isHidden()) {
            return false;
        }
        if (info.isDir()) {
            return true;
        }
        return isSupportedDocument(info.suffix());
    }

    bool lessThan(const QModelIndex& sourceLeft, const QModelIndex& sourceRight) const override
    {
        QFileSystemModel* fs = qobject_cast<QFileSystemModel*>(sourceModel());
        if (!fs) {
            return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);
        }
        const QFileInfo leftInfo = fs->fileInfo(sourceLeft);
        const QFileInfo rightInfo = fs->fileInfo(sourceRight);
        const bool leftDir = leftInfo.isDir();
        const bool rightDir = rightInfo.isDir();
        if (leftDir != rightDir) {
            return leftDir;
        }

        const QString leftName = leftInfo.fileName();
        const QString rightName = rightInfo.fileName();
        // 自然排序前先统一小写，保证不区分大小写；完全相同时再用原串做稳定区分
        int cmp = naturalCompare(leftName.toLower(), rightName.toLower());
        if (cmp != 0) {
            return cmp < 0;
        }
        cmp = naturalCompare(leftName, rightName);
        if (cmp != 0) {
            return cmp < 0;
        }
        return leftName < rightName;
    }

private:
    QIcon folderIcon_;
    QIcon fileIcon_;
};

/**
 * 文件树视图：自行处理鼠标双击，保证只发送双击事件（无前置按下）时也能正确响应。
 */
class FileTreeView : public QTreeView
{
public:
    using DoubleClickHandler = std::function<void(const QModelIndex&)>;

    explicit FileTreeView(QWidget* parent = nullptr)
        : QTreeView(parent)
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
            const QModelIndex index = indexAt(event->pos());
            if (index.isValid()) {
                doubleClickHandler_(index);
                event->accept();
                return;
            }
        }
        QTreeView::mouseDoubleClickEvent(event);
    }

private:
    DoubleClickHandler doubleClickHandler_;
};

FileTreePanel::FileTreePanel(QWidget* parent)
    : QWidget(parent)
{
    fsModel_ = new QFileSystemModel(this);
    fsModel_->setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot);
    fsModel_->setReadOnly(true);

    proxy_ = new FileTreeFilterProxyModel(this);
    proxy_->setSourceModel(fsModel_);
    proxy_->setDynamicSortFilter(true);
    proxy_->sort(0, Qt::AscendingOrder);

    auto* fileTreeView = new FileTreeView(this);
    fileTreeView->setDoubleClickHandler([this](const QModelIndex& index) {
        onDoubleClicked(index);
    });
    tree_ = fileTreeView;
    tree_->setObjectName(QStringLiteral("FileTreeView"));
    tree_->setModel(proxy_);
    tree_->setHeaderHidden(true);
    tree_->hideColumn(1);
    tree_->hideColumn(2);
    tree_->hideColumn(3);
    tree_->setUniformRowHeights(true);
    tree_->setAnimated(false);
    tree_->setExpandsOnDoubleClick(false);
    tree_->setIndentation(14);
    tree_->setFrameShape(QFrame::NoFrame);
    tree_->setRootIsDecorated(true);
    tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
    tree_->setAttribute(Qt::WA_TranslucentBackground);
    tree_->viewport()->setAutoFillBackground(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(tree_);

    connect(tree_, &QTreeView::expanded, this, &FileTreePanel::onExpanded);
    connect(tree_, &QTreeView::collapsed, this, &FileTreePanel::onCollapsed);
    connect(tree_, &QTreeView::doubleClicked, this, &FileTreePanel::onDoubleClicked);
    connect(fsModel_, &QFileSystemModel::directoryLoaded, this, &FileTreePanel::onDirectoryLoaded);
}

void FileTreePanel::setIconColors(const QColor& folderColor, const QColor& fileColor)
{
    auto* proxy = static_cast<FileTreeFilterProxyModel*>(proxy_);
    if (!proxy) {
        return;
    }
    proxy->setIconColors(folderColor, fileColor);
    if (tree_) {
        tree_->viewport()->update();
    }
}

void FileTreePanel::setRootPath(const QString& dir)
{
    if (dir.isEmpty()) {
        suppressPersist_ = true;
        rootPath_.clear();
        expandedDirs_.clear();
        loadedDirs_.clear();
        pendingExpansions_.clear();
        fsModel_->setRootPath(QString());
        tree_->setRootIndex(QModelIndex());
        suppressPersist_ = false;
        return;
    }

    const QString absRoot = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
    rootPath_ = absRoot;
    expandedDirs_.clear();
    loadedDirs_.clear();
    pendingExpansions_.clear();

    // 读取该根目录已记住的展开目录（最多 256 个）
    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    settings.beginGroup(expandedGroupKey(absRoot));
    const QStringList stored = settings.value(QStringLiteral("dirs")).toStringList();
    settings.endGroup();

    QSet<QString> seen;
    for (const QString& raw : stored) {
        if (raw.isEmpty()) {
            continue;
        }
        const QString path = QDir::cleanPath(raw);
        if (path == absRoot || !isUnderRoot(path) || seen.contains(path)) {
            continue;
        }
        seen.insert(path);
        pendingExpansions_.append(path);
        if (pendingExpansions_.size() >= kMaxExpandedDirs) {
            break;
        }
    }

    suppressPersist_ = true;
    tree_->setRootIndex(QModelIndex());
    const QModelIndex sourceRoot = fsModel_->setRootPath(absRoot);
    tree_->setRootIndex(proxy_->mapFromSource(sourceRoot));
    suppressPersist_ = false;

    applyPendingExpansions();
    applySelectedFile();
    // 根目录已被模型缓存时可能不会再发 directoryLoaded，下一轮事件循环再尝试一次
    QTimer::singleShot(0, this, &FileTreePanel::applyPendingExpansions);
    QTimer::singleShot(0, this, &FileTreePanel::applySelectedFile);
}

void FileTreePanel::refresh()
{
    if (rootPath_.isEmpty()) {
        return;
    }

    const QString root = rootPath_;
    suppressPersist_ = true;
    tree_->setRootIndex(QModelIndex());
    fsModel_->setRootPath(QString());
    const QModelIndex sourceRoot = fsModel_->setRootPath(root);
    tree_->setRootIndex(proxy_->mapFromSource(sourceRoot));
    suppressPersist_ = false;

    loadedDirs_.clear();
    // 重新加载根目录后再次展开已记住的目录
    pendingExpansions_ = expandedDirs_.values();
    std::sort(pendingExpansions_.begin(), pendingExpansions_.end(),
              [](const QString& a, const QString& b) {
                  const int da = pathDepth(a);
                  const int db = pathDepth(b);
                  if (da != db) {
                      return da < db;
                  }
                  return a < b;
              });
    if (pendingExpansions_.size() > kMaxExpandedDirs) {
        pendingExpansions_ = pendingExpansions_.mid(0, kMaxExpandedDirs);
    }
    applyPendingExpansions();
    applySelectedFile();
    QTimer::singleShot(0, this, &FileTreePanel::applyPendingExpansions);
    QTimer::singleShot(0, this, &FileTreePanel::applySelectedFile);
}

void FileTreePanel::onExpanded(const QModelIndex& index)
{
    if (suppressPersist_ || !index.isValid()) {
        return;
    }
    const QModelIndex sourceIndex = proxy_->mapToSource(index);
    const QFileInfo info = fsModel_->fileInfo(sourceIndex);
    if (!info.isDir()) {
        return;
    }
    const QString path = QDir::cleanPath(info.absoluteFilePath());
    if (path == rootPath_ || !isUnderRoot(path)) {
        return;
    }
    if (!expandedDirs_.contains(path) || pendingExpansions_.contains(path)) {
        expandedDirs_.insert(path);
        pendingExpansions_.removeAll(path);
        saveExpandedState();
    }
}

void FileTreePanel::onCollapsed(const QModelIndex& index)
{
    if (suppressPersist_ || !index.isValid()) {
        return;
    }
    const QModelIndex sourceIndex = proxy_->mapToSource(index);
    const QFileInfo info = fsModel_->fileInfo(sourceIndex);
    if (!info.isDir()) {
        return;
    }
    const QString path = QDir::cleanPath(info.absoluteFilePath());
    const QString prefix = path + QLatin1Char('/');

    // 折叠父目录时一并移除其后代，保持记录与实际可见展开状态一致
    QStringList toRemove;
    for (const QString& dir : expandedDirs_) {
        if (dir == path || dir.startsWith(prefix)) {
            toRemove.append(dir);
        }
    }
    for (const QString& dir : toRemove) {
        expandedDirs_.remove(dir);
    }
    for (int i = pendingExpansions_.size() - 1; i >= 0; --i) {
        const QString& dir = pendingExpansions_.at(i);
        if (dir == path || dir.startsWith(prefix)) {
            pendingExpansions_.removeAt(i);
        }
    }
    saveExpandedState();
}

void FileTreePanel::onDoubleClicked(const QModelIndex& index)
{
    if (!index.isValid()) {
        return;
    }
    const QModelIndex sourceIndex = proxy_->mapToSource(index);
    if (!sourceIndex.isValid()) {
        return;
    }
    const QFileInfo info = fsModel_->fileInfo(sourceIndex);
    if (info.isDir()) {
        // 自定义双击切换展开/折叠（关闭 QTreeView 默认的只展开行为），不发出文件激活信号
        if (tree_->isExpanded(index)) {
            tree_->collapse(index);
        } else {
            tree_->expand(index);
        }
        return;
    }
    if (info.isFile()) {
        emit fileActivated(QDir::cleanPath(info.absoluteFilePath()));
    }
}

void FileTreePanel::onDirectoryLoaded(const QString& path)
{
    loadedDirs_.insert(QDir::cleanPath(path));
    applyPendingExpansions();
    applySelectedFile();
}

void FileTreePanel::setSelectedFile(const QString& absolutePath)
{
    const QString cleaned = absolutePath.isEmpty() ? QString() : QDir::cleanPath(absolutePath);
    if (selectedFile_ == cleaned) {
        return;
    }
    selectedFile_ = cleaned;
    applySelectedFile();
}

void FileTreePanel::applySelectedFile()
{
    if (!tree_ || !proxy_ || !fsModel_) {
        return;
    }
    if (selectedFile_.isEmpty() || rootPath_.isEmpty() || !isUnderRoot(selectedFile_)) {
        tree_->clearSelection();
        tree_->setCurrentIndex(QModelIndex());
        return;
    }
    const QModelIndex sourceIndex = fsModel_->index(selectedFile_);
    if (!sourceIndex.isValid()) {
        // 目录/文件尚未加载：保留目标路径，等 directoryLoaded 后重试
        return;
    }
    const QModelIndex proxyIndex = proxy_->mapFromSource(sourceIndex);
    if (!proxyIndex.isValid()) {
        return;
    }
    QModelIndex parent = proxyIndex.parent();
    while (parent.isValid()) {
        tree_->expand(parent);
        parent = parent.parent();
    }
    tree_->setCurrentIndex(proxyIndex);
    tree_->scrollTo(proxyIndex, QAbstractItemView::EnsureVisible);
}

void FileTreePanel::applyPendingExpansions()
{
    if (rootPath_.isEmpty() || pendingExpansions_.isEmpty()) {
        return;
    }

    std::sort(pendingExpansions_.begin(), pendingExpansions_.end(),
              [](const QString& a, const QString& b) {
                  const int da = pathDepth(a);
                  const int db = pathDepth(b);
                  if (da != db) {
                      return da < db;
                  }
                  return a < b;
              });

    bool progressed = true;
    while (progressed && !pendingExpansions_.isEmpty()) {
        progressed = false;
        for (int i = 0; i < pendingExpansions_.size();) {
            const QString path = pendingExpansions_.at(i);
            if (!isUnderRoot(path)) {
                pendingExpansions_.removeAt(i);
                continue;
            }
            const QString parentPath = QDir::cleanPath(QFileInfo(path).absolutePath());
            QModelIndex parentSource = fsModel_->index(parentPath);
            const bool parentLoaded = loadedDirs_.contains(parentPath)
                || (parentSource.isValid() && fsModel_->rowCount(parentSource) > 0);
            if (!parentLoaded) {
                ++i;
                continue;
            }

            const QModelIndex sourceIndex = fsModel_->index(path);
            if (!sourceIndex.isValid()) {
                // 目录已不存在，丢弃记录
                pendingExpansions_.removeAt(i);
                expandedDirs_.remove(path);
                continue;
            }
            const QModelIndex proxyIndex = proxy_->mapFromSource(sourceIndex);
            if (!proxyIndex.isValid()) {
                pendingExpansions_.removeAt(i);
                expandedDirs_.remove(path);
                continue;
            }
            if (!tree_->isExpanded(proxyIndex)) {
                QSignalBlocker blocker(tree_);
                tree_->expand(proxyIndex);
            }
            expandedDirs_.insert(path);
            pendingExpansions_.removeAt(i);
            progressed = true;
        }
    }
}

void FileTreePanel::saveExpandedState()
{
    if (rootPath_.isEmpty()) {
        return;
    }

    // 合并已展开与尚待恢复的目录，避免恢复中途操作丢失记录
    QSet<QString> all;
    for (const QString& dir : expandedDirs_) {
        all.insert(dir);
    }
    for (const QString& dir : pendingExpansions_) {
        all.insert(dir);
    }

    QStringList dirs;
    dirs.reserve(all.size());
    for (const QString& dir : all) {
        const QString clean = QDir::cleanPath(dir);
        if (clean == rootPath_ || !isUnderRoot(clean)) {
            continue;
        }
        dirs.append(clean);
    }
    std::sort(dirs.begin(), dirs.end());
    if (dirs.size() > kMaxExpandedDirs) {
        dirs = dirs.mid(0, kMaxExpandedDirs);
    }

    QSettings settings(QStringLiteral("QingMo"), QStringLiteral("QingMo"));
    settings.beginGroup(expandedGroupKey(rootPath_));
    if (dirs.isEmpty()) {
        settings.remove(QStringLiteral("dirs"));
    } else {
        settings.setValue(QStringLiteral("dirs"), dirs);
    }
    settings.endGroup();
    settings.sync();
}

QString FileTreePanel::expandedGroupKey(const QString& rootAbs) const
{
    const QByteArray digest = QCryptographicHash::hash(rootAbs.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("fileTree/expanded/") + QString::fromLatin1(digest);
}

bool FileTreePanel::isUnderRoot(const QString& path) const
{
    if (rootPath_.isEmpty()) {
        return false;
    }
    QString prefix = rootPath_;
    if (!prefix.endsWith(QLatin1Char('/'))) {
        prefix += QLatin1Char('/');
    }
    return path.startsWith(prefix);
}

} // namespace qingmo
