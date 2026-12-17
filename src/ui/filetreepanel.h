// QingMo - 文件树面板（自然排序、Markdown 过滤、展开状态持久化）
#pragma once

#include <QColor>
#include <QModelIndex>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QFileSystemModel;
class QTreeView;

namespace qingmo {

class FileTreeFilterProxyModel;

class FileTreePanel : public QWidget
{
    Q_OBJECT

public:
    explicit FileTreePanel(QWidget* parent = nullptr);
    ~FileTreePanel() override = default;

    /** 设置根目录（绝对路径），并恢复该根已记住的展开目录。 */
    void setRootPath(const QString& dir);
    /** 当前根目录绝对路径；未设置时为空。 */
    QString rootPath() const { return rootPath_; }
    /** 重新读取当前根目录内容。 */
    void refresh();
    /**
     * 同步当前活动文档到文件树选中项（空路径清除选中）。
     * 用于标签页切换/关闭时反映真正打开的文件，避免选中高亮长期停留在旧项。
     */
    void setSelectedFile(const QString& absolutePath);
    /**
     * 设置文件树文件夹/文档线性图标颜色（随主题刷新）。
     * @param folderColor 文件夹图标颜色；无效时回退为系统默认图标。
     * @param fileColor 文档图标颜色；无效时回退为系统默认图标。
     */
    void setIconColors(const QColor& folderColor, const QColor& fileColor);

signals:
    void fileActivated(const QString& absolutePath);

private:
    void onExpanded(const QModelIndex& index);
    void onCollapsed(const QModelIndex& index);
    void onDoubleClicked(const QModelIndex& index);
    void onDirectoryLoaded(const QString& path);
    void applyPendingExpansions();
    /** 在代理模型中定位并选中 selectedFile_；未加载时等待 directoryLoaded 重试。 */
    void applySelectedFile();
    void saveExpandedState();
    QString expandedGroupKey(const QString& rootAbs) const;
    bool isUnderRoot(const QString& path) const;

    static constexpr int kMaxExpandedDirs = 256;

    QFileSystemModel* fsModel_ = nullptr;
    FileTreeFilterProxyModel* proxy_ = nullptr;
    QTreeView* tree_ = nullptr;
    QString rootPath_;
    QString selectedFile_;
    QSet<QString> expandedDirs_;
    QSet<QString> loadedDirs_;
    QStringList pendingExpansions_;
    bool suppressPersist_ = false;
};

} // namespace qingmo
