// QingMo - 外部文件变更监听服务实现
#include "services/filewatchservice.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>

namespace qingmo {

namespace {

/** 文件系统事件防抖间隔（毫秒）。 */
constexpr int kDebounceIntervalMs = 200;

} // namespace

ExternalFileWatcher::ExternalFileWatcher(QObject* parent)
    : QObject(parent)
{
    debounceTimer_.setSingleShot(true);
    debounceTimer_.setInterval(kDebounceIntervalMs);

    connect(&debounceTimer_, &QTimer::timeout,
            this, &ExternalFileWatcher::onDebounceTimeout);
    connect(&watcher_, &QFileSystemWatcher::fileChanged,
            this, &ExternalFileWatcher::onWatcherEvent);
    connect(&watcher_, &QFileSystemWatcher::directoryChanged,
            this, &ExternalFileWatcher::onWatcherEvent);
}

ExternalFileWatcher::~ExternalFileWatcher()
{
    // 析构时停止定时器并移除全部监听路径，避免悬空事件
    clear();
}

void ExternalFileWatcher::setFile(const QString& absolutePath)
{
    if (absolutePath.isEmpty()) {
        clear();
        return;
    }

    // 先清理旧监听与状态，再记录新文件基线并开始监听
    debounceTimer_.stop();
    removeWatchPaths();

    filePath_ = absolutePath;
    directoryPath_ = QFileInfo(absolutePath).absolutePath();

    const Snapshot current = snapshotFor(filePath_);
    baseline_ = current;
    known_ = current;

    ensureWatchPaths();
}

void ExternalFileWatcher::clear()
{
    debounceTimer_.stop();
    removeWatchPaths();

    filePath_.clear();
    directoryPath_.clear();
    baseline_ = Snapshot();
    known_ = Snapshot();
}

QString ExternalFileWatcher::filePath() const
{
    return filePath_;
}

void ExternalFileWatcher::updateBaseline()
{
    if (filePath_.isEmpty()) {
        return;
    }

    // 自身加载/保存后：同步刷新基线为当前磁盘状态，并丢弃尚未到期的防抖检查
    debounceTimer_.stop();

    const Snapshot current = snapshotFor(filePath_);
    baseline_ = current;
    known_ = current;

    // 原子替换或外部删除后监听可能已被移除，这里重新确保文件/目录监听
    ensureWatchPaths();
}

bool ExternalFileWatcher::hasExternalChange() const
{
    if (filePath_.isEmpty()) {
        return false;
    }
    return !sameSnapshot(snapshotFor(filePath_), baseline_);
}

void ExternalFileWatcher::onWatcherEvent(const QString& path)
{
    Q_UNUSED(path);

    if (filePath_.isEmpty()) {
        return;
    }

    // 任意文件或目录事件都重新计时，合并短时间内连续的写入/重命名事件
    scheduleCheck();
}

void ExternalFileWatcher::onDebounceTimeout()
{
    checkExternalState();
}

ExternalFileWatcher::Snapshot ExternalFileWatcher::snapshotFor(const QString& path)
{
    Snapshot snapshot;
    const QFileInfo info(path);
    snapshot.exists = info.exists() && info.isFile();
    if (snapshot.exists) {
        snapshot.mtimeMs = info.lastModified().toMSecsSinceEpoch();
        snapshot.size = info.size();
    }
    return snapshot;
}

bool ExternalFileWatcher::sameSnapshot(const Snapshot& a, const Snapshot& b)
{
    return a.exists == b.exists
        && a.mtimeMs == b.mtimeMs
        && a.size == b.size;
}

void ExternalFileWatcher::scheduleCheck()
{
    // 单次定时器：每次事件重置 200ms 计时
    debounceTimer_.start();
}

void ExternalFileWatcher::checkExternalState()
{
    if (filePath_.isEmpty()) {
        return;
    }

    const Snapshot current = snapshotFor(filePath_);

    if (!current.exists) {
        if (known_.exists) {
            // 基线/最近已知状态存在而当前已消失：通知一次并停止监听该文件
            known_ = current;
            removeWatchPaths();
            emit fileRemovedExternally(filePath_);
        } else {
            // 已确认不存在，确保不再保留已失效的文件监听，避免重复通知
            removeFileWatch();
        }
        return;
    }

    // 文件存在：原子替换后 Qt 可能已把文件路径移出监听，这里重新挂回
    ensureWatchPaths();

    if (!sameSnapshot(current, known_)) {
        // 相对最近一次确认状态发生变化：先更新已知状态避免重复触发，
        // 这样后续新的外部修改仍能再次触发信号
        known_ = current;
        emit fileChangedExternally(filePath_);
    }
    // 快照与 known_ 相同（例如自身保存事件在 updateBaseline 之后才到达）则静默忽略
}

void ExternalFileWatcher::ensureWatchPaths()
{
    if (filePath_.isEmpty()) {
        return;
    }

    // 目录监听用于捕获“临时文件 + rename 覆盖”等原子替换
    if (!directoryPath_.isEmpty()
        && QFileInfo::exists(directoryPath_)
        && !watcher_.directories().contains(directoryPath_)) {
        watcher_.addPath(directoryPath_);
    }

    // 文件存在且尚未被监听时重新 addPath（原子替换后旧 inode 监听会失效）
    if (QFileInfo::exists(filePath_)
        && !watcher_.files().contains(filePath_)) {
        watcher_.addPath(filePath_);
    }
}

void ExternalFileWatcher::removeWatchPaths()
{
    const QStringList files = watcher_.files();
    if (!files.isEmpty()) {
        watcher_.removePaths(files);
    }
    const QStringList dirs = watcher_.directories();
    if (!dirs.isEmpty()) {
        watcher_.removePaths(dirs);
    }
}

void ExternalFileWatcher::removeFileWatch()
{
    if (filePath_.isEmpty()) {
        return;
    }
    const QStringList files = watcher_.files();
    if (files.contains(filePath_)) {
        watcher_.removePath(filePath_);
    }
}

} // namespace qingmo
