// QingMo - 外部文件变更监听服务（监听单个本地文件是否被外部修改或删除）
#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

namespace qingmo {

/**
 * 监听单个本地文件是否被外部修改/删除。自身保存后调用 updateBaseline() 抑制误报。
 *
 * 实现要点：
 * 1. 同时监听文件本身和所在目录，捕获“写临时文件 + rename 覆盖”的原子保存方式；
 * 2. 所有文件系统事件经 200ms 单次防抖后统一检查磁盘快照；
 * 3. 内部维护两份快照：baseline（供 hasExternalChange 比较）与 known（最近一次确认的磁盘状态，
 *    用于避免重复触发）；setFile/updateBaseline 会把两者都更新为当前磁盘状态。
 */
class ExternalFileWatcher : public QObject
{
    Q_OBJECT

public:
    explicit ExternalFileWatcher(QObject* parent = nullptr);
    ~ExternalFileWatcher() override;

    /**
     * 开始监听并记录基线（mtime/size/存在性）。
     * @param absolutePath 目标文件绝对路径；空串等价于 clear()
     */
    void setFile(const QString& absolutePath);

    /** 停止监听并清空路径与基线状态。 */
    void clear();

    /** 返回当前监听的文件路径；未监听时返回空串。 */
    QString filePath() const;

    /** 自身加载/保存后刷新基线，并确保文件仍处于监听状态。 */
    void updateBaseline();

    /** 与基线比较当前磁盘状态（不触发信号）；无监听文件时返回 false。 */
    bool hasExternalChange() const;

signals:
    /** 文件被外部修改（相对最近一次确认的磁盘状态发生变化）。 */
    void fileChangedExternally(const QString& path);

    /** 文件被外部删除（或移动离开原路径）；同一状态只通知一次。 */
    void fileRemovedExternally(const QString& path);

private slots:
    /** QFileSystemWatcher 的文件/目录变更统一入口。 */
    void onWatcherEvent(const QString& path);

    /** 防抖到期后检查磁盘状态。 */
    void onDebounceTimeout();

private:
    /** 磁盘快照：存在性 + 修改时间（毫秒）+ 文件大小。 */
    struct Snapshot {
        bool exists = false;
        qint64 mtimeMs = 0;
        qint64 size = -1;
    };

    /** 读取指定路径的当前磁盘快照。 */
    static Snapshot snapshotFor(const QString& path);

    /** 比较两个快照是否完全一致。 */
    static bool sameSnapshot(const Snapshot& a, const Snapshot& b);

    /** 重新启动 200ms 单次防抖定时器。 */
    void scheduleCheck();

    /** 防抖到期后的实际检查逻辑。 */
    void checkExternalState();

    /** 确保文件本身与所在目录都在 QFileSystemWatcher 中。 */
    void ensureWatchPaths();

    /** 移除当前全部监听路径（文件与目录）。 */
    void removeWatchPaths();

    /** 仅移除文件本身的监听路径。 */
    void removeFileWatch();

    /** 同时监听文件与其所在目录。 */
    QFileSystemWatcher watcher_;

    /** 单次 200ms 防抖定时器。 */
    QTimer debounceTimer_;

    /** 目标文件绝对路径；空表示未监听。 */
    QString filePath_;

    /** 目标文件所在目录路径。 */
    QString directoryPath_;

    /** 基线快照：setFile/updateBaseline 时记录，供 hasExternalChange 比较。 */
    Snapshot baseline_;

    /** 最近已知/已确认的磁盘快照：抑制重复触发，更新后仍可感知新的外部修改。 */
    Snapshot known_;
};

} // namespace qingmo
