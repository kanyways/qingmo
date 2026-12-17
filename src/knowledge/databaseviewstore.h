// QingMo - 数据库视图配置存储（多视图 JSON 持久化，纯 QtCore）
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/** 数据库视图排序方向。 */
enum class DatabaseViewSortDirection {
    /** 升序。 */
    Ascending,
    /** 降序。 */
    Descending
};

/** 一个数据库视图配置。 */
struct DatabaseViewConfig {
    /** 安全标识，仅允许 [A-Za-z0-9_-]；新增时为空会自动生成。 */
    QString id;
    /** 视图名称，去空白后非空且全局唯一（忽略大小写）。 */
    QString name;
    /** 搜索筛选文本（原样保存，允许包含空格）。 */
    QString filterText;
    /** 标签筛选列表（去空白、去空项、忽略大小写去重并保留首次出现顺序）。 */
    QStringList tags;
    /** 排序列标识（如 title/tags/words/modified/backlinks/path 或自定义列名；空表示默认）。 */
    QString sortColumn;
    /** 排序方向（非法枚举值归一为升序）。 */
    DatabaseViewSortDirection sortDirection = DatabaseViewSortDirection::Ascending;
    /** 可见自定义列列表（去空白、去空项、去重并保留顺序）。 */
    QStringList visibleCustomColumns;
};

/**
 * 数据库视图配置存储：多个视图配置保存在单个 JSON 文件中。
 *
 * JSON 结构：
 * {"version":1,"defaultViewId":"view-...","views":[
 *   {"id":...,"name":...,"filterText":...,"tags":[...],"sortColumn":...,
 *    "sortDirection":"asc|desc","visibleCustomColumns":[...]}]}
 *
 * - 构造可注入自定义文件路径（便于测试），默认 <AppDataLocation>/database/views.json；
 * - 保存使用 QSaveFile 原子替换并自动创建父目录；
 * - 读取缺失/空/损坏/版本不符文件返回 false 并清空内存状态，不崩溃；
 * - 单条损坏条目在加载时跳过，不影响其余合法视图；
 * - 名称忽略大小写唯一；首个新增视图在无默认视图时自动成为默认视图；
 * - 删除默认视图后默认回退到剩余列表的首个视图（无视图时为空）。
 */
class DatabaseViewStore
{
public:
    /** 当前 JSON 文件格式版本。 */
    static constexpr int kFileVersion = 1;
    /** 视图名称最大字符数。 */
    static constexpr int kMaxNameChars = 120;
    /** 视图配置文件最大字节数（1 MiB，防止异常大文件占用内存）。 */
    static constexpr int kMaxFileBytes = 1024 * 1024;

    /** 使用默认路径构造（不立即读写磁盘）。 */
    DatabaseViewStore();
    /** 指定配置文件路径构造（传入空路径时 load/save 会失败）；不立即读写磁盘。 */
    explicit DatabaseViewStore(const QString& filePath);

    /** 返回配置文件路径。 */
    QString filePath() const;

    /** 默认配置文件路径：<AppDataLocation>/database/views.json。 */
    static QString defaultFilePath();

    /** 校验视图标识是否非空且仅包含 [A-Za-z0-9_-]。 */
    static bool isValidViewId(const QString& id);

    /**
     * 从磁盘加载视图配置。
     * 缺失、空文件、损坏 JSON、版本不符或读取失败时清空内存数据并返回 false。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool load(QString* error = nullptr);

    /** 以 QSaveFile 原子写入 JSON 文件；路径为空或写入失败返回 false 并写入 error。 */
    bool save(QString* error = nullptr) const;

    /** 返回全部视图副本（保持存储/插入顺序）。 */
    QVector<DatabaseViewConfig> views() const;

    /** 按 id 查找视图；未找到返回 nullptr。指针在下次增删改前有效。 */
    const DatabaseViewConfig* find(const QString& id) const;

    /** 按名称查找视图（去空白、忽略大小写）；未找到返回 nullptr。 */
    const DatabaseViewConfig* findByName(const QString& name) const;

    /** 返回默认视图 id；未设置时为空。 */
    QString defaultViewId() const;

    /** 返回默认视图配置；未设置或不存在返回 nullptr。 */
    const DatabaseViewConfig* defaultView() const;

    /**
     * 新增视图。
     * id 为空时自动生成 view-<12位十六进制>；成功后回填规范化后的配置到 item。
     * 名称为空/过长、id 非法/重复、名称重复均失败。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool add(DatabaseViewConfig* view, QString* error = nullptr);

    /**
     * 更新已有视图（按 id 匹配，全字段替换为规范化后的配置）。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    bool update(const DatabaseViewConfig& view, QString* error = nullptr);

    /** 重命名指定视图；名称仍需满足非空、长度与唯一性约束。 */
    bool rename(const QString& id, const QString& newName, QString* error = nullptr);

    /** 删除指定视图；若为默认视图则回退到首个剩余视图。 */
    bool remove(const QString& id, QString* error = nullptr);

    /** 将指定视图设为默认视图；id 不存在返回 false。 */
    bool setDefault(const QString& id, QString* error = nullptr);

    /** 清空内存中的全部视图与默认设置（不触碰磁盘）。 */
    void clear();

private:
    /** 规范化视图字段：裁剪名称/排序列、过滤空标签与列、归一非法排序方向。 */
    static DatabaseViewConfig normalizedView(const DatabaseViewConfig& source);
    /** 返回指定 id 的下标；不存在返回 -1。 */
    int indexOf(const QString& id) const;
    /** 判断是否存在同名视图（忽略大小写，excludeId 用于更新/重命名排除自身）。 */
    bool hasDuplicateName(const QString& name, const QString& excludeId) const;

    /** 视图配置文件路径。 */
    QString m_filePath;
    /** 默认视图 id。 */
    QString m_defaultViewId;
    /** 内存中的视图列表（保持插入/文件顺序）。 */
    QVector<DatabaseViewConfig> m_views;
};

} // namespace qingmo
